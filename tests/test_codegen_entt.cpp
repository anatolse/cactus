// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity,bugprone-unchecked-optional-access)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "common/codegen_error.hpp"
#include "common/error_reporter.hpp"
#include "frontend/archetype_reachability.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/semantic_analyzer.hpp"
#include "frontend/trait_writers.hpp"

#include "backends/cpp-entt/component_emitter.hpp"
#include "backends/cpp-entt/cpp_entt_codegen.hpp"
#include "backends/cpp-entt/event_emitter.hpp"
#include "backends/cpp-entt/relation_emitter.hpp"
#include "backends/cpp-entt/system_emitter.hpp"
#include "backends/cpp-entt/type_utils.hpp"

#include "linked_program.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <regex>

using namespace cactus;

static std::size_t count_occurrences(const std::string& text, const std::string& needle) {
    std::size_t count = 0;
    std::size_t pos   = 0;
    while ((pos = text.find(needle, pos)) != std::string::npos) {
        ++count;
        pos += needle.size();
    }
    return count;
}

// The definition matching `signature_fragment`, skipping forward declarations of it.
static std::string generated_function(const std::string& code, const std::string& signature_fragment) {
    auto start = code.find(signature_fragment);
    while (start != std::string::npos && code.find(";\n", start) < code.find('{', start)) {
        start = code.find(signature_fragment, start + 1);
    }
    REQUIRE(start != std::string::npos);
    const auto end = code.find("\n}\n\n", start);
    REQUIRE(end != std::string::npos);
    return code.substr(start, end - start + 3);
}

// A load or unload boundary dispatches, drains, commits, then settles persistence requests.
static void check_boundary_activation_order(const std::string& code) {
    const auto boundary = generated_function(
        code, "void generated_run_boundary_activation(entt::registry& registry, const Occurrence& occurrence) {");
    const auto dispatch = boundary.find("generated_dispatch_event(registry, occurrence);");
    const auto drain    = boundary.find("generated_drain_event_cascade(registry);");
    const auto commit   = boundary.find("generated_commit_activation(registry);");
    const auto settle   = boundary.find("generated_process_persistence_boundary(registry);");
    REQUIRE(dispatch != std::string::npos);
    REQUIRE(drain != std::string::npos);
    REQUIRE(commit != std::string::npos);
    REQUIRE(settle != std::string::npos);
    CHECK(dispatch < drain);
    CHECK(drain < commit);
    CHECK(commit < settle);
}

// Drops each block between `begin` and `end`, keeping what follows an `#else` marker inside it.
static std::string without_blocks(const std::string& code,
                                  const std::string& begin,
                                  const std::string& otherwise,
                                  const std::string& end_marker) {
    std::string result;
    std::size_t position = 0;
    while (true) {
        const auto start = code.find(begin, position);
        if (start == std::string::npos) {
            result += code.substr(position);
            return result;
        }
        result += code.substr(position, start - position);
        const auto end = code.find(end_marker, start);
        REQUIRE(end != std::string::npos);
        const auto else_marker = code.find(otherwise, start);
        if (else_marker != std::string::npos && else_marker < end) {
            const auto kept_start = else_marker + otherwise.size();
            result += code.substr(kept_start, end - kept_start);
        }
        position = end + end_marker.size();
    }
}

// The code a build without CACTUS_LINEARIZATION_HARNESS and CACTUS_WORLD_DIGEST compiles.
static std::string without_linearization_harness(const std::string& code) {
    const auto walk = without_blocks(
        code,
        "#if defined(CACTUS_LINEARIZATION_HARNESS) || defined(CACTUS_WORLD_DIGEST) || defined(CACTUS_REFERENCE_DIFF)\n",
        "#else  // CACTUS_LINEARIZATION_HARNESS || CACTUS_WORLD_DIGEST || CACTUS_REFERENCE_DIFF\n",
        "#endif  // CACTUS_LINEARIZATION_HARNESS || CACTUS_WORLD_DIGEST || CACTUS_REFERENCE_DIFF\n");
    const auto digest = without_blocks(walk,
                                       "#if defined(CACTUS_LINEARIZATION_HARNESS) || defined(CACTUS_WORLD_DIGEST)\n",
                                       "#else  // CACTUS_LINEARIZATION_HARNESS || CACTUS_WORLD_DIGEST\n",
                                       "#endif  // CACTUS_LINEARIZATION_HARNESS || CACTUS_WORLD_DIGEST\n");
    return without_blocks(digest,
                          "#ifdef CACTUS_LINEARIZATION_HARNESS\n",
                          "#else  // CACTUS_LINEARIZATION_HARNESS\n",
                          "#endif  // CACTUS_LINEARIZATION_HARNESS\n");
}

// The payload parameter name of a generated handler function, whatever its spelling.
static std::string handler_payload_param(const std::string& function) {
    const std::string signature_prefix = "(entt::registry& registry, const ";
    const auto type_start              = function.find(signature_prefix);
    REQUIRE(type_start != std::string::npos);
    const auto name_start = function.find("& ", type_start + signature_prefix.size());
    REQUIRE(name_start != std::string::npos);
    const auto name_end = function.find(',', name_start);
    REQUIRE(name_end != std::string::npos);
    return function.substr(name_start + 2, name_end - name_start - 2);
}

// system_emitter.cpp's gen_temp_name()/foreach_temp_name() mangle compiler-generated
// temporaries with a per-call-site line/column suffix (e.g. "cactus_gen_spawned_12_5") so they
// can never collide with a user-authored DSL identifier spliced into the same scope. Test
// fixtures can't predict the exact suffix in advance, so locate the full mangled identifier by
// its stable prefix (e.g. "cactus_gen_spawned_") and reuse the returned name to check its later,
// consistent occurrences.
static std::string extract_temp_name(const std::string& code, const std::string& prefix) {
    const auto start = code.find(prefix);
    if (start == std::string::npos) {
        return {};
    }
    auto end = start;
    while (end < code.size() && (std::isalnum(static_cast<unsigned char>(code[end])) != 0 || code[end] == '_')) {
        ++end;
    }
    return code.substr(start, end - start);
}

// Returns true when source already starts with a module declaration.
static bool starts_with_module_decl(const std::string& src) {
    const auto first = src.find_first_not_of(" \t\r\n");
    if (first == std::string::npos || src.compare(first, 6, "module") != 0) {
        return false;
    }
    const auto after = first + 6;
    return after < src.size() && std::isspace(static_cast<unsigned char>(src[after])) != 0;
}

// Erase canonical identity from a resolved declaration map so the codegen uses
// the (now-empty) module_name and produces unqualified C++ names. Tests that
// want a specific module prefix assign trait.module_name themselves after calling
// full_pipeline.  canonical_id is kept so find_decl_by_symbol can still locate
// entries when looking up by resolved SymbolId from AST nodes.
template <typename Map>
static void clear_module_identity(Map& map) {
    for (auto& [key, decl] : map) {
        decl.module_name = "";
        if (decl.symbol_id.has_value()) {
            decl.symbol_id->module.name = "";
        }
    }
}

// Minimal std.input pub-symbol surface for tests whose sources declare input
// bindings. Registered under alias "inp"; the canonical path "std.input" also
// resolves through the unified resolver's canonical-qualifier support.
static ModuleImports std_input_imports() {
    ImportedSymbols syms;
    syms.module_name    = "std.input";
    const auto add_enum = [&syms](const std::string& name, std::vector<std::string> variants) {
        ResolvedEnum enm;
        enm.name         = name;
        enm.module_name  = "std.input";
        enm.symbol_id    = make_symbol_id(SymbolKind::Enum, "std.input", name);
        enm.canonical_id = make_canonical_id(*enm.symbol_id);
        enm.variants     = std::move(variants);
        syms.enums[name] = std::move(enm);
    };
    add_enum("Key",
             {"A",     "B",     "C",    "D",    "E",      "F",        "G",     "H",     "I",      "J",     "K",
              "L",     "M",     "N",    "O",    "P",      "Q",        "R",     "S",     "T",      "U",     "V",
              "W",     "X",     "Y",    "Z",    "Zero",   "One",      "Two",   "Three", "Four",   "Five",  "Six",
              "Seven", "Eight", "Nine", "Left", "Right",  "Up",       "Down",  "Space", "Escape", "Enter", "Backspace",
              "Tab",   "Shift", "Ctrl", "Alt",  "PageUp", "PageDown", "Insert", "Delete", "Home", "End", "Minus", "Equal", "F1", "F2", "F3",
              "F4",    "F5",    "F6",   "F7",   "F8",     "F9",       "F10",   "F11",   "F12"});
    add_enum("MouseButton", {"Left", "Right", "Middle", "Side", "Extra"});
    add_enum("GamepadButton",
             {"South",
              "North",
              "East",
              "West",
              "L1",
              "L2",
              "R1",
              "R2",
              "Start",
              "Select",
              "L3",
              "R3",
              "DPadUp",
              "DPadDown",
              "DPadLeft",
              "DPadRight"});
    add_enum("GamepadAxis", {"LeftX", "LeftY", "RightX", "RightY", "L2Axis", "R2Axis"});
    ResolvedFunc set_cursor_captured;
    set_cursor_captured.name         = "set_cursor_captured";
    set_cursor_captured.module_name  = "std.input";
    set_cursor_captured.symbol_id    = make_symbol_id(SymbolKind::Func, "std.input", "set_cursor_captured");
    set_cursor_captured.canonical_id = make_canonical_id(*set_cursor_captured.symbol_id);
    set_cursor_captured.is_pub       = true;
    set_cursor_captured.is_extern    = true;
    set_cursor_captured.params.push_back(
        ResolvedParam{.name = "captured", .type = {.kind = TypeKind::Bool, .name = "bool"}});
    syms.funcs.emplace(set_cursor_captured.name, std::move(set_cursor_captured));
    ModuleImports imports;
    imports.add("inp", std::move(syms));
    return imports;
}

static DecoratedProgram full_pipeline_from_file(const std::string& source,
                                                const std::string& filename,
                                                ProgramNode& program_out,
                                                const ModuleImports& imports = ModuleImports{}) {
    const std::string src = starts_with_module_decl(source) ? source : "module test\n" + source;
    ErrorReporter errors;
    Lexer lexer(src, filename, errors);
    auto tokens = lexer.tokenize();
    REQUIRE_FALSE(errors.has_errors());
    Parser parser(std::move(tokens), errors);
    program_out = parser.parse_program();
    REQUIRE_FALSE(errors.has_errors());
    SemanticAnalyzer analyzer(errors);
    auto result = analyzer.analyze(program_out, imports);
    REQUIRE_FALSE(errors.has_errors());
    // Clear module identity so codegen produces unqualified C++ names.
    // Tests that need qualified names assign module_name explicitly after this call.
    result.module_name = "";
    clear_module_identity(result.traits);
    clear_module_identity(result.structs);
    clear_module_identity(result.enums);
    clear_module_identity(result.funcs);
    return result;
}

static DecoratedProgram full_pipeline(const std::string& source,
                                      ProgramNode& program_out,
                                      const ModuleImports& imports = ModuleImports{}) {
    return full_pipeline_from_file(source, "test.cactus", program_out, imports);
}

TEST_CASE("Codegen EnTT: component struct from trait", "[codegen-entt]") {
    ResolvedTrait trait;
    trait.name        = "Position";
    trait.module_name = "test.codegen";
    trait.fields.push_back({.name       = "x",
                            .type       = {.kind = TypeKind::Float, .name = "float"},
                            .is_let     = false,
                            .is_var     = true,
                            .is_persist = false,
                            .is_pub     = false});
    trait.fields.push_back({.name       = "y",
                            .type       = {.kind = TypeKind::Float, .name = "float"},
                            .is_let     = false,
                            .is_var     = true,
                            .is_persist = false,
                            .is_pub     = false});

    auto code = EnttComponentEmitter::emit_component(trait);
    CHECK(code.contains("namespace cactus_gen::test::codegen {\nstruct Position"));
    CHECK(code.contains("float x{}"));
    CHECK(code.contains("float y{}"));
    // Should NOT have std::vector (that's SoA)
    CHECK(!code.contains("std::vector"));
}

TEST_CASE("cpp-entt lowers external handlers to canonical contract-shaped callbacks", "[codegen][concise]") {
    std::string source = R"(
module game

pub extern event frame:
    dt: float

event Contact:
    amount: int

trait Position:
    var value: float

trait Velocity:
    var value: float

trait Disabled

template Particle:
    Position:
        value = 0.0

phase simulate:
    from:
        frame

extern rule Integrate:
    each:
        Position
        Velocity
    on simulate:
        reads:
            Position
        projects:
            Position
        writes:
            Velocity
        emits:
            Contact
        commands:
            spawn Particle
            destroy
            add Disabled
            remove Disabled
        effects:
            physics

extern rule Monitor:
    on simulate:
        effects:
            host.observe
)";
    SECTION("legacy blocks") {}
    SECTION("compact clauses") {
        const std::vector<std::pair<std::string, std::string>> replacements{
            {"    each:\n        Position\n        Velocity", "    each: Position, Velocity"},
            {"        reads:\n            Position", "        reads: Position"},
            {"        projects:\n            Position", "        projects: Position"},
            {"        writes:\n            Velocity", "        writes: Velocity"},
            {"        emits:\n            Contact", "        emits: Contact"},
            {"        commands:\n            spawn Particle\n            destroy\n            add Disabled\n           "
             " remove Disabled",
             "        commands: spawn Particle, destroy, add Disabled, remove Disabled"},
            {"        effects:\n            physics", "        effects: physics"},
            {"        effects:\n            host.observe", "        effects: host.observe"}};
        for (const auto& [block, compact] : replacements) {
            const auto position = source.find(block);
            REQUIRE(position != std::string::npos);
            source.replace(position, block.size(), compact);
        }
    }
    ProgramNode ast;
    auto program = full_pipeline(source, ast);

    const auto generated = CppEnttCodegen::generate(program);

    const std::string integrate_capabilities_head =
        "namespace cactus_gen::game::Integrate {\ntemplate <class Trigger>\nstruct Capabilities;\n\ntemplate <>\n"
        "struct Capabilities<::cactus_gen::game::SimulatePhase> {";
    CHECK(generated.contains(integrate_capabilities_head));
    CHECK(generated.contains("void emit(::cactus_gen::ContactEvent occurrence) const"));
    CHECK(generated.contains("[[nodiscard]] entt::entity spawn_particle() const"));
    CHECK(generated.contains("void destroy(entt::entity target) const"));
    CHECK(
        generated.contains("requires(std::same_as<T, ::cactus_gen::game::Disabled>)\n"
                           "    void add(entt::entity target, T value = {}) const"));
    CHECK(
        generated.contains("requires(std::same_as<T, ::cactus_gen::game::Disabled>)\n"
                           "    void remove(entt::entity target) const"));
    CHECK(generated.contains("EffectService effect_physics() const noexcept"));
    CHECK(
        generated.contains("requires(std::same_as<T, ::cactus_gen::game::Position>)\n"
                           "    [[nodiscard]] auto project(entt::entity target) const"));
    CHECK(generated.contains("if (!registry.valid(target)) { return static_cast<T*>(nullptr); }"));
    CHECK(generated.contains("return &::cactus::runtime::entt_backend::project_trait<T>(registry, target);"));
    CHECK(
        generated.contains("void on(const ::cactus_gen::game::SimulatePhase& trigger, entt::entity entity, "
                           "const ::cactus_gen::game::Position&, ::cactus_gen::game::Velocity&, "
                           "const Capabilities<::cactus_gen::game::SimulatePhase>& capabilities);"));
    CHECK(generated.contains(
        "for (const auto entity : registry.view<::cactus_gen::game::Position, ::cactus_gen::game::Velocity>())"));
    CHECK(generated.contains("::cactus_gen::game::Integrate::on(phase, entity"));
    CHECK(
        generated.contains("::cactus_gen::game::Integrate::Capabilities<::cactus_gen::game::SimulatePhase>{registry}"));

    const auto integrate_capabilities = generated.find(integrate_capabilities_head);
    REQUIRE(integrate_capabilities != std::string::npos);
    const auto integrate_capabilities_end = generated.find("\n};\n\n", integrate_capabilities);
    REQUIRE(integrate_capabilities_end != std::string::npos);
    const auto integrate_surface =
        generated.substr(integrate_capabilities, integrate_capabilities_end - integrate_capabilities);
    CHECK(!integrate_surface.contains("std::function"));
    CHECK(integrate_surface.contains("auto project(entt::entity target)"));
    CHECK(integrate_surface.contains("void emit("));
    CHECK(integrate_surface.contains("effect_physics"));
    CHECK(!integrate_surface.contains("effect_host_observe"));

    CHECK(generated.contains("namespace cactus_gen::game::Monitor {"));
    CHECK(
        generated.contains("void on(const ::cactus_gen::game::SimulatePhase& trigger, "
                           "const Capabilities<::cactus_gen::game::SimulatePhase>& capabilities);"));
    CHECK(generated.contains("::cactus_gen::game::Monitor::on(phase, "));
    const auto monitor_capabilities =
        generated.find("namespace cactus_gen::game::Monitor {\ntemplate <class Trigger>\nstruct Capabilities;");
    REQUIRE(monitor_capabilities != std::string::npos);
    const auto monitor_capabilities_end = generated.find("\n};\n\n", monitor_capabilities);
    REQUIRE(monitor_capabilities_end != std::string::npos);
    const auto monitor_surface =
        generated.substr(monitor_capabilities, monitor_capabilities_end - monitor_capabilities);
    CHECK(!monitor_surface.contains("void emit("));
    CHECK(!monitor_surface.contains("project("));
    CHECK(!monitor_surface.contains("void add("));
    CHECK(monitor_surface.contains("effect_host_observe"));
    CHECK(!monitor_surface.contains("effect_physics"));
    CHECK(!generated.contains("integrate_tick(entt::registry& registry)"));
    CHECK(!generated.contains("monitor_tick(entt::registry& registry)"));
}

TEST_CASE("cpp-entt rejects two effects that lower to one capability method", "[codegen][external-handler]") {
    const auto* const source = R"(
module game

pub extern event frame:
    dt: float

phase simulate:
    from:
        frame

extern rule Monitor:
    on simulate:
        effects:
            host.observe
            host_observe
)";
    ProgramNode ast;
    auto program = full_pipeline(source, ast);
    try {
        (void)CppEnttCodegen::generate(program);
        FAIL("codegen accepted two effects with one method name");
    } catch (const CodegenError& error) {
        CHECK(error.location().line > 0);
        CHECK(std::string(error.what()).contains("effects 'host.observe' and 'host_observe'"));
        CHECK(std::string(error.what()).contains("effect_host_observe"));
    }
}

TEST_CASE("cpp-entt lowers an external set command to a queue-only typed patch capability",
          "[codegen-entt][external-handler][deferred-set]") {
    const auto* const source = R"(
module game

pub extern event frame:
    dt: float

trait Health:
    var current: int = 10
    var max: int = 10

trait Aim:
    var other: entity_id

phase simulate:
    from:
        frame

extern rule Heal:
    each:
        Aim
    on simulate:
        reads:
            Aim
        commands:
            set Health
)";
    ProgramNode ast;
    auto program = full_pipeline(source, ast);

    const auto generated    = CppEnttCodegen::generate(program);
    CHECK(generated.contains("struct SetPatch<::cactus_gen::game::Health> {"));
    CHECK(generated.contains("std::optional<decltype(::cactus_gen::game::Health::current)> current;"));
    CHECK(generated.contains("std::optional<decltype(::cactus_gen::game::Health::max)> max;"));

    const auto capabilities = generated.find("struct Capabilities<::cactus_gen::game::SimulatePhase> {");
    REQUIRE(capabilities != std::string::npos);
    const auto capabilities_end = generated.find("\n};\n\n", capabilities);
    REQUIRE(capabilities_end != std::string::npos);
    const auto surface = generated.substr(capabilities, capabilities_end - capabilities);

    CHECK(
        surface.contains("requires(std::same_as<T, ::cactus_gen::game::Health>)\n"
                         "    void set(entt::entity target, ::cactus_gen::detail::SetPatch<T> patch) const"));
    CHECK(surface.contains("StructuralCommand::Kind::Set"));
    CHECK(surface.contains("registry.valid(target) ? registry.try_get<T>(target) : nullptr"));
    CHECK(!surface.contains("retain_construction"));
    CHECK(!surface.contains("::cactus_gen::game::Health&"));
    CHECK(!surface.contains("::cactus_gen::game::Health*"));

    const auto callback = generated.find("void on(const ::cactus_gen::game::SimulatePhase& trigger");
    REQUIRE(callback != std::string::npos);
    const auto callback_signature = generated.substr(callback, generated.find(';', callback) - callback);
    CHECK(!callback_signature.contains("Health"));
}

// A field's default member initializer must come from the trait's own `=
// expression` in the parsed AST (the DSL source of truth), not a backend-side
// copy that can silently drift from it — so `emit_component` takes the
// program's AST and looks the default up by (module, trait, field) instead of
// hardcoding it. A field with no declared default still falls back to `{}`
// (checked by the pre-existing "component struct from trait" test above,
// which calls `emit_component` with no AST at all).
TEST_CASE("Codegen EnTT: component struct field defaults come from the trait's own declaration",
          "[codegen-entt][defaults]") {
    ProgramNode ast;
    auto decorated = full_pipeline(
        "trait Defaults:\n"
        "    var f: float = 1.5\n"
        "    var v2: vec2 = vec2(1.0, 2.0)\n"
        "    var v3: vec3 = vec3(1.0, 2.0, 3.0)\n"
        "    var q: quat = quat(0.0, 0.0, 0.0, 1.0)\n"
        "    var flag: bool = true\n"
        "    var n: int = 7\n"
        "    var c: color = #FF0000FF\n"
        "    var items: list[int] = [1, 2]\n"
        "    var empty_items: list[int] = []\n"
        "    var s: string = \"hi\"\n"
        "    var empty_s: string = \"\"\n"
        "    var required: float\n",
        ast);

    ResolvedTrait defaults;
    defaults.name        = "Defaults";
    defaults.module_name = "test";  // full_pipeline auto-prepends `module test`
    defaults.fields.push_back({.name = "f", .type = {.kind = TypeKind::Float, .name = "float"}, .is_var = true});
    defaults.fields.push_back({.name = "v2", .type = {.kind = TypeKind::Vec2, .name = "vec2"}, .is_var = true});
    defaults.fields.push_back({.name = "v3", .type = {.kind = TypeKind::Vec3, .name = "vec3"}, .is_var = true});
    defaults.fields.push_back({.name = "q", .type = {.kind = TypeKind::Quat, .name = "quat"}, .is_var = true});
    defaults.fields.push_back({.name = "flag", .type = {.kind = TypeKind::Bool, .name = "bool"}, .is_var = true});
    defaults.fields.push_back({.name = "n", .type = {.kind = TypeKind::Int, .name = "int"}, .is_var = true});
    defaults.fields.push_back({.name = "c", .type = {.kind = TypeKind::Color, .name = "color"}, .is_var = true});
    const auto int_element = std::make_shared<TypeInfo>(TypeInfo{.kind = TypeKind::Int, .name = "int"});
    defaults.fields.push_back(
        {.name = "items", .type = {.kind = TypeKind::List, .name = "list", .element = int_element}, .is_var = true});
    defaults.fields.push_back({.name   = "empty_items",
                               .type   = {.kind = TypeKind::List, .name = "list", .element = int_element},
                               .is_var = true});
    defaults.fields.push_back({.name = "s", .type = {.kind = TypeKind::String, .name = "string"}, .is_var = true});
    defaults.fields.push_back(
        {.name = "empty_s", .type = {.kind = TypeKind::String, .name = "string"}, .is_var = true});
    defaults.fields.push_back({.name = "required", .type = {.kind = TypeKind::Float, .name = "float"}, .is_var = true});

    const auto code = EnttComponentEmitter::emit_component(defaults, decorated);
    CHECK(code.contains("float f = 1.5F;"));
    CHECK(code.contains("Vector2 v2 = vec2(1.0F, 2.0F);"));
    CHECK(code.contains("Vector3 v3 = vec3(1.0F, 2.0F, 3.0F);"));
    CHECK(code.contains("Quat q = quat(0.0F, 0.0F, 0.0F, 1.0F);"));
    CHECK(code.contains("bool flag = true;"));
    CHECK(code.contains("int n = 7;"));
    CHECK(code.contains("CactusColor c = color_from_bytes(255, 0, 0, 255);"));
    CHECK(code.contains("std::vector<int> items = {1, 2};"));
    CHECK(code.contains("std::vector<int> empty_items;"));
    CHECK(code.contains("std::string s = \"hi\";"));
    // A declared `= ""` default is redundant with std::string's own default
    // construction, and spelling it out trips clang-tidy's
    // readability-redundant-string-init on generated output.
    CHECK(code.contains("std::string empty_s;"));
    CHECK(!code.contains("empty_s = \"\""));
    CHECK(code.contains("float required{};"));
}

// Trait names can collide across modules (e.g. stdlib declares a trait named
// "WorldTransform" once in `std.transform.flat` and once in
// `std.transform.volume`, with different defaults) — the AST lookup must key
// off the enclosing module, not match the first same-named trait it finds.
TEST_CASE("Codegen EnTT: same-named traits in different modules resolve independent defaults",
          "[codegen-entt][defaults]") {
    ProgramNode ast_a;
    full_pipeline("module mod_a\n\ntrait Thing:\n    var x: float = 1.0\n", ast_a);
    ProgramNode ast_b;
    full_pipeline("module mod_b\n\ntrait Thing:\n    var x: float = 2.0\n", ast_b);

    ProgramNode combined;
    for (auto& decl : ast_a.declarations) {
        combined.declarations.push_back(std::move(decl));
    }
    for (auto& decl : ast_b.declarations) {
        combined.declarations.push_back(std::move(decl));
    }
    DecoratedProgram combined_program;
    combined_program.ast = &combined;

    ResolvedTrait thing_a;
    thing_a.name        = "Thing";
    thing_a.module_name = "mod_a";
    thing_a.fields.push_back({.name = "x", .type = {.kind = TypeKind::Float, .name = "float"}, .is_var = true});

    ResolvedTrait thing_b;
    thing_b.name        = "Thing";
    thing_b.module_name = "mod_b";
    thing_b.fields.push_back({.name = "x", .type = {.kind = TypeKind::Float, .name = "float"}, .is_var = true});

    const auto code_a = EnttComponentEmitter::emit_component(thing_a, combined_program);
    CHECK(code_a.contains("float x = 1.0F;"));

    const auto code_b = EnttComponentEmitter::emit_component(thing_b, combined_program);
    CHECK(code_b.contains("float x = 2.0F;"));
}

// A default expression may call a module-aliased stdlib extern func (e.g.
// stdlib's own `rand.seeded(0)`), which needs the same stdlib call-site
// rewriting handler-body assignments already get — the DecoratedProgram
// overload of emit_expr, not the bare-AST one.
TEST_CASE("Codegen EnTT: field default calling a module-aliased stdlib func resolves to the runtime namespace",
          "[codegen-entt][defaults][stdlib]") {
    ResolvedFunc seeded;
    seeded.name         = "seeded";
    seeded.module_name  = "std.random";
    seeded.symbol_id    = make_symbol_id(SymbolKind::Func, "std.random", "seeded");
    seeded.canonical_id = make_canonical_id(*seeded.symbol_id);
    seeded.is_pub       = true;
    seeded.is_extern    = true;
    seeded.effect_summary = std::unordered_set<std::string>{};
    seeded.params.push_back(ResolvedParam{.name = "s", .type = {.kind = TypeKind::Int, .name = "int"}});
    seeded.return_type = TypeInfo{.kind = TypeKind::Int, .name = "int"};
    ImportedSymbols random;
    random.module_name = "std.random";
    random.funcs.emplace(seeded.name, std::move(seeded));
    ModuleImports imports;
    imports.add("rand", std::move(random));

    ProgramNode ast;
    auto decorated = full_pipeline(
        "use std.random as rand\n"
        "trait TreeRng:\n"
        "    var rng: int = rand.seeded(0)\n",
        ast,
        imports);

    ResolvedTrait tree_rng;
    tree_rng.name        = "TreeRng";
    tree_rng.module_name = "test";
    tree_rng.fields.push_back({.name = "rng", .type = {.kind = TypeKind::Int, .name = "int"}, .is_var = true});

    const auto code = EnttComponentEmitter::emit_component(tree_rng, decorated);
    CHECK(code.contains("cactus::runtime::stdlib::random::seeded(0)"));
}

TEST_CASE("Codegen EnTT: registry view rule", "[codegen-entt]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event step:\n"
        "    dt: float\n"
        "trait Pos:\n"
        "    var x: float\n"
        "    var y: float\n"
        "rule Move:\n"
        "    each:\n"
        "        Pos\n"
        "    on step:\n"
        "        x = x + step.dt\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("void move_on("));
            CHECK(code.contains("entt::registry& registry"));
            CHECK(code.contains("const ::cactus_gen::stepEvent& step"));
            CHECK(code.contains("pos_comp.x = (pos_comp.x + step.dt)"));
            CHECK(code.contains("registry.view<::cactus_gen::Pos>()"));
            CHECK(code.contains("view.each([&](entt::entity entity, [[maybe_unused]] ::cactus_gen::Pos& pos_comp)"));
            CHECK(!code.contains("registry.storage<entt::entity>()"));
            CHECK(!code.contains("cactus_try_get_projected_or_durable_Pos(registry, entity)"));
        }
    }
}

TEST_CASE("Codegen EnTT: filtered handler body is emitted once and both dispatch sites call it", "[codegen-entt]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event step:\n"
        "    dt: float\n"
        "trait Pos:\n"
        "    var x: float\n"
        "    var y: float\n"
        "rule Move:\n"
        "    each:\n"
        "        Pos\n"
        "    on step:\n"
        "        x = x + step.dt\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            // The rewritten handler body's distinguishing statement appears
            // exactly once in the generated function, not once per dispatch site.
            CHECK(count_occurrences(code, "pos_comp.x = (pos_comp.x + step.dt)") == 1);

            const auto handler_body_name = extract_temp_name(code, "cactus_gen_handler_body_");
            REQUIRE_FALSE(handler_body_name.empty());
            CHECK(code.contains("auto " + handler_body_name + " = [&](entt::entity entity"));

            const auto recipient_branch = code.find("if (cactus_recipient.has_value()) {");
            REQUIRE(recipient_branch != std::string::npos);
            const auto broadcast_branch = code.find("} else {", recipient_branch);
            REQUIRE(broadcast_branch != std::string::npos);

            // Both the recipient-targeted branch and the broadcast view.each
            // branch invoke the shared lambda by call, not by re-splicing it.
            const auto recipient_call = code.find(handler_body_name + "(entity", recipient_branch);
            REQUIRE(recipient_call != std::string::npos);
            CHECK(recipient_call < broadcast_branch);

            const auto broadcast_call = code.find(handler_body_name + "(entity", broadcast_branch);
            REQUIRE(broadcast_call != std::string::npos);
        }
    }
}

static std::string generated_struct(const std::string& code, const std::string& name) {
    const auto start = code.find("struct " + name + " {");
    REQUIRE(start != std::string::npos);
    const auto end = code.find("\n};\n", start);
    REQUIRE(end != std::string::npos);
    return code.substr(start, end - start + 4);
}

TEST_CASE("Codegen EnTT: event struct", "[codegen-entt]") {
    ResolvedEvent event;
    event.name = "Damage";
    event.fields.push_back({.name = "amount", .type = {.kind = TypeKind::Int, .name = "int"}});

    const auto code = EnttEventEmitter::emit_event(event, "game");
    CHECK(code ==
          "namespace cactus_gen::game {\nstruct DamageEvent {\n    int amount{};\n};\n}  // namespace "
          "cactus_gen::game\n");

    ProgramNode program;
    auto decorated = full_pipeline(
        "event Damage:\n"
        "   amount: int\n",
        program);
    for (auto& decl : program.declarations) {
        if (auto* node = std::get_if<EventNode>(&decl)) {
            auto sink = EnttEventEmitter::emit_sink_connection(*node, decorated);
            CHECK(sink.contains("dispatcher.sink<::cactus_gen::DamageEvent>"));
        }
    }
}

TEST_CASE("Codegen EnTT: an event supports entity and vector payload fields", "[codegen-entt][events]") {
    ResolvedEvent event;
    event.name = "Contact";
    event.fields.push_back({.name = "other", .type = {.kind = TypeKind::EntityId, .name = "entity_id"}});
    event.fields.push_back({.name = "overlap", .type = {.kind = TypeKind::Vec2, .name = "vec2"}});

    const auto code = EnttEventEmitter::emit_event(event, "game");
    CHECK(code.contains("entt::entity other{entt::null};"));
    CHECK(code.contains("Vector2 overlap{};"));
}

TEST_CASE("Codegen EnTT: an unset entity_id field starts stale, never as the first entity",
          "[codegen-entt][entity-handles]") {
    ProgramNode program;
    const auto decorated = full_pipeline(
        "struct Link:\n"
        "    target: entity_id\n"
        "    weight: int\n"
        "trait Holder:\n"
        "    var who: entity_id\n"
        "    var link: Link\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(generated_struct(code, "Holder").contains("entt::entity who{entt::null};"));
    const auto link = generated_struct(code, "Link");
    CHECK(link.contains("entt::entity target{entt::null};"));
    CHECK(link.contains("int weight{};"));
}

TEST_CASE("Codegen EnTT: enum-typed event field resolves to its generated enum class type",
          "[codegen-entt][events][enum]") {
    const auto gizmo_mode = make_symbol_id(SymbolKind::Enum, "std.editor", "GizmoMode");
    ResolvedEvent event;
    event.name        = "EditorModeChanged";
    event.module_name = "std.editor";
    event.fields.push_back(
        {.name = "previous_mode", .type = {.kind = TypeKind::Enum, .name = "GizmoMode", .symbol_id = gizmo_mode}});
    event.fields.push_back(
        {.name = "current_mode", .type = {.kind = TypeKind::Enum, .name = "GizmoMode", .symbol_id = gizmo_mode}});

    const auto code = EnttEventEmitter::emit_event(event, "std_editor__EditorModeChangedEvent");
    CHECK(code.contains("::cactus_gen::stdlib::editor::GizmoMode previous_mode{};"));
    CHECK(code.contains("::cactus_gen::stdlib::editor::GizmoMode current_mode{};"));
}

TEST_CASE("Codegen EnTT: quat event field gets the backend quaternion type", "[codegen-entt][events]") {
    ProgramNode program;
    const auto decorated = full_pipeline(
        "event Turn:\n"
        "    rotation: quat\n"
        "    amount: int\n",
        program);

    const auto turn = generated_struct(CppEnttCodegen::generate(decorated), "TurnEvent");
    CHECK(turn == "struct TurnEvent {\n    Quat rotation{};\n    int amount{};\n};\n");
}

TEST_CASE("Codegen EnTT: struct, enum, and entity_id event fields use the trait field types",
          "[codegen-entt][events]") {
    ProgramNode program;
    const auto decorated = full_pipeline(
        "struct Stats:\n"
        "    hp: int\n"
        "enum Mode:\n"
        "    Calm\n"
        "    Angry\n"
        "trait Holder:\n"
        "    var stats: Stats\n"
        "    var mode: Mode\n"
        "    var who: entity_id\n"
        "event Changed:\n"
        "    stats: Stats\n"
        "    mode: Mode\n"
        "    who: entity_id\n",
        program);

    const auto code    = CppEnttCodegen::generate(decorated);
    const auto holder  = generated_struct(code, "Holder");
    const auto changed = generated_struct(code, "ChangedEvent");
    const auto field_type = [](const std::string& text, const std::string& field) {
        const auto end = text.find(" " + field + "{");
        REQUIRE(end != std::string::npos);
        const auto start = text.rfind("    ", end) + 4;
        return text.substr(start, end - start);
    };
    for (const auto* field : {"stats", "mode", "who"}) {
        INFO(field);
        CHECK(field_type(changed, field) == field_type(holder, field));
    }
    CHECK(field_type(changed, "who") == "entt::entity");
    CHECK(field_type(changed, "stats") != "int");
    CHECK(field_type(changed, "mode") != "int");
}

TEST_CASE("Codegen EnTT: an AST event with no resolved event is an internal error", "[codegen-entt][events]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event Turn:\n"
        "    amount: int\n",
        program);
    decorated.events.clear();

    CHECK_THROWS_AS(CppEnttCodegen::generate(decorated), std::runtime_error);
}

TEST_CASE("Codegen EnTT: an event struct is the same with and without an AST", "[codegen-entt][events]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event Turn:\n"
        "    rotation: quat\n"
        "    amount: int\n",
        program);
    decorated.module_name = "test";

    const auto with_ast    = generated_struct(CppEnttCodegen::generate(decorated), "TurnEvent");
    decorated.ast       = nullptr;
    const auto without_ast = generated_struct(CppEnttCodegen::generate(decorated), "TurnEvent");
    CHECK(with_ast == without_ast);
}

TEST_CASE("Codegen EnTT: full pipeline", "[codegen-entt]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick: \n"
        "    dt: float\n"
        "trait Pos:\n    persist var x: float\n    persist var y: float\n"
        "rule Move:\n"
        "    each:\n"
        "        Pos\n"
        "    on tick:\n"
        "        x = x + tick.dt\n ",
        program);

    auto code = CppEnttCodegen::generate(decorated);

    CHECK(code.contains("Generated by Cactus DSL Compiler (cpp-entt backend)"));
    CHECK(code.contains("#include <entt/entt.hpp>"));
    CHECK(code.contains("#include <raylib.h>"));
    CHECK(code.contains("struct Pos"));
    CHECK(code.contains("backends/cpp-entt/runtime.hpp"));
    CHECK(code.contains("ProjectConfig generated_project_config() {"));
    CHECK(code.contains("generated_init_project(entt::registry& registry)"));
    CHECK(code.contains("generated_update_project(entt::registry& registry, entt::dispatcher& dispatcher, float dt)"));
    CHECK(!code.contains("move_tick(registry"));
    CHECK(!code.contains("struct TickEvent"));
    CHECK(code.contains("int main()"));
    CHECK(code.contains("InitWindow(config.window_width, config.window_height, config.window_title)"));
    // Generated entrypoints disable raylib's default ESC-quits-window
    // behavior immediately after window creation (backend-cpp-entrypoints),
    // so authored gameplay can repurpose Escape without the window closing.
    CHECK(
        code.contains("InitWindow(config.window_width, config.window_height, config.window_title);\n"
                      "    SetExitKey(KEY_NULL);\n"
                      "    SetTraceLogLevel(LOG_WARNING);\n"));
    CHECK(code.contains("entt::registry registry;"));
    CHECK(code.contains("entt::dispatcher dispatcher;"));
    CHECK(code.contains("cactus::runtime::entt_backend::generated_setup_dispatcher(dispatcher);"));
    CHECK(code.contains("cactus::runtime::entt_backend::generated_init_project(registry);"));
    CHECK(code.contains("cactus::runtime::entt_backend::generated_update_project(registry, dispatcher, dt);"));
    CHECK(code.contains("BeginDrawing();"));
    CHECK(code.contains("ClearBackground(RAYWHITE);"));
    CHECK(code.contains("cactus::runtime::entt_backend::generated_render_project(registry, dispatcher);"));
    CHECK(code.contains("EndDrawing();"));

    // Persist hooks
    CHECK(code.contains("void persist_save(const ::cactus_gen::Pos& comp)"));
    CHECK(code.contains("void persist_load(::cactus_gen::Pos& comp)"));

    CHECK(!code.contains("replicate_"));
}

TEST_CASE("Codegen EnTT: std.input mouse button actions and mouse_position lower to runtime helpers",
          "[codegen-entt][input][mouse]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.input as inp\n"
        "pub event input\n"
        "input Select: button\n"
        "    mouse = inp.MouseButton.Left\n"
        "trait MouseState:\n"
        "    var pos: vec2\n"
        "rule ReadMouse:\n"
        "    each:\n"
        "        MouseState\n"
        "    on input:\n"
        "        if input.pressed(Select):\n"
        "            pos = input.mouse_position()\n",
        program,
        std_input_imports());

    const auto code = CppEnttCodegen::generate(decorated);

    CHECK(code.contains("int cactus_input_button_mouse(std::uint8_t button) noexcept"));
    CHECK(code.contains("return MOUSE_BUTTON_LEFT;"));
    CHECK(code.contains("cactus::runtime::entt_backend::pressed(action)"));
    CHECK(code.contains("cactus::runtime::entt_backend::mouse_position()"));
}

// ── Golden input-binding tests (unified-name-resolution change, task 1.8) ──
// Guard against the dead-input regression where unmatched binding spellings
// silently emitted `0`/`-1` constants.

TEST_CASE("Codegen EnTT: axis bindings emit raylib key constants, never dead zeros", "[codegen-entt][input][golden]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.input as inp\n"
        "pub event input\n"
        "input MoveX: axis\n"
        "    negative = inp.Key.A\n"
        "    positive = inp.Key.D\n"
        "input MoveY: axis\n"
        "    negative = inp.Key.W\n"
        "    positive = inp.Key.S\n",
        program,
        std_input_imports());

    const auto code = CppEnttCodegen::generate(decorated);
    const auto axis = generated_function(code, "float cactus_input_axis_value");
    CHECK(axis.contains("KEY_A"));
    CHECK(axis.contains("KEY_D"));
    CHECK(axis.contains("KEY_W"));
    CHECK(axis.contains("KEY_S"));
    // The dead-input fallback shape must never appear.
    CHECK(!axis.contains("return 0 - 0;"));
}

TEST_CASE("Codegen EnTT: button key and mouse bindings emit raylib constants", "[codegen-entt][input][golden]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.input as inp\n"
        "pub event input\n"
        "input Jump: button\n"
        "    key = inp.Key.Space\n"
        "input Fire: button\n"
        "    mouse = inp.MouseButton.Left\n",
        program,
        std_input_imports());

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("return KEY_SPACE;"));
    CHECK(code.contains("return MOUSE_BUTTON_LEFT;"));
}

TEST_CASE("Codegen EnTT: buttons with the same binding share one case body", "[codegen-entt][input][lint]") {
    ProgramNode program;
    auto decorated = full_pipeline("use std.input as inp\n"
                                   "pub event input\n"
                                   "input Back: button\n"
                                   "    key = inp.Key.Escape\n"
                                   "input Fire: button\n"
                                   "    mouse = inp.MouseButton.Left\n"
                                   "input Quit: button\n"
                                   "    key = inp.Key.Escape\n",
                                   program,
                                   std_input_imports());

    const auto code  = CppEnttCodegen::generate(decorated);
    const auto key   = code.substr(code.find("int cactus_input_button_key("),
                                    code.find("int cactus_input_button_mouse(") - code.find("int cactus_input_button_key("));
    const auto mouse = generated_function(code, "int cactus_input_button_mouse(");
    CHECK(key.contains("        case static_cast<::cactus_gen::detail::InputButton>(0):\n"
                       "        case static_cast<::cactus_gen::detail::InputButton>(2):\n"
                       "            return KEY_ESCAPE;\n"));
    CHECK(count_occurrences(key, "return KEY_ESCAPE;") == 1);
    CHECK_FALSE(key.contains("InputButton>(1)"));
    CHECK(mouse.contains("        case static_cast<::cactus_gen::detail::InputButton>(1):\n"
                         "            return MOUSE_BUTTON_LEFT;\n"));
    CHECK_FALSE(mouse.contains("return -1;\n        case"));
    CHECK(count_occurrences(mouse, "case ") == 1);
}

TEST_CASE("Codegen EnTT: alias and canonical binding spellings generate identical code",
          "[codegen-entt][input][golden][canonical]") {
    ProgramNode alias_program;
    auto alias_decorated = full_pipeline(
        "use std.input as inp\n"
        "pub event input\n"
        "input Jump: button\n"
        "    key = inp.Key.Space\n",
        alias_program,
        std_input_imports());
    const auto alias_code = CppEnttCodegen::generate(alias_decorated);

    ProgramNode canonical_program;
    auto canonical_decorated = full_pipeline(
        "use std.input as inp\n"
        "pub event input\n"
        "input Jump: button\n"
        "    key = std.input.Key.Space\n",
        canonical_program,
        std_input_imports());
    const auto canonical_code = CppEnttCodegen::generate(canonical_decorated);

    CHECK(alias_code == canonical_code);
    CHECK(alias_code.contains("return KEY_SPACE;"));
}

TEST_CASE("Codegen EnTT: extern func generates runtime header include", "[codegen-entt][extern-func]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub extern func lerp(a: float, b: float, t: float) float\n"
        "trait Pos:\n    var x: float\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("#include \"common/cactus_runtime.hpp\""));
}

TEST_CASE("Codegen EnTT: no extern func means no runtime header", "[codegen-entt][extern-func]") {
    ProgramNode program;
    auto decorated = full_pipeline("trait Pos:\n    var x: float\n", program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(!code.contains("#include \"cactus_runtime.hpp\""));
}

TEST_CASE("Codegen EnTT: extern func body is not emitted", "[codegen-entt][extern-func]") {
    ProgramNode program;
    auto decorated = full_pipeline("pub extern func sin(a: float) float\n", program);

    auto code = CppEnttCodegen::generate(decorated);
    // No function definition should be emitted for the extern func
    // (the include is present but no function body)
    CHECK(!code.contains("float sin("));
}

TEST_CASE("Codegen EnTT: imported stdlib math alias lowers to runtime namespace",
          "[codegen-entt][extern-func][stdlib]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.math as math\n"
        "event tick:\n"
        "    dt: float\n"
        "trait Value:\n"
        "    var x: float\n"
        "rule Demo:\n"
        "    each:\n"
        "        Value\n"
        "    on tick:\n"
        "        x = math.lerp(0.0, 10.0, 0.5)\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::stdlib::math::lerp(0.0F, 10.0F, 0.5F)"));
}

TEST_CASE("Codegen EnTT: unqualified imported stdlib func lowers to runtime namespace",
          "[codegen-entt][extern-func][stdlib]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.math\n"
        "event tick:\n"
        "    dt: float\n"
        "trait Value:\n"
        "    var x: float\n"
        "rule Demo:\n"
        "    each:\n"
        "        Value\n"
        "    on tick:\n"
        "        x = lerp(0.0, 10.0, 0.5)\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::stdlib::math::lerp(0.0F, 10.0F, 0.5F)"));
}

TEST_CASE("Codegen EnTT: std.input extern calls lower to backend runtime namespace",
          "[codegen-entt][extern-func][stdlib][input]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub event tick:\n"
        "    dt: float\n"
        "use std.input\n"
        "input Jump: button\n"
        "    key = std.input.Key.Space\n"
        "trait Controller:\n"
        "    var active: bool = false\n"
        "rule Demo:\n"
        "    each:\n"
        "        Controller\n"
        "    on tick:\n"
        "        active = down(Jump)\n",
        program,
        std_input_imports());

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::entt_backend::down(::cactus_gen::detail::K_JUMP)"));
}

TEST_CASE("Codegen EnTT: cursor capture aliases and canonical calls lower identically",
          "[codegen-entt][extern-func][stdlib][input][cursor]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.input as inp\n"
        "pub event tick:\n"
        "    dt: float\n"
        "rule Cursor:\n"
        "    on tick:\n"
        "        inp.set_cursor_captured(true)\n"
        "        std.input.set_cursor_captured(false)\n",
        program,
        std_input_imports());

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(count_occurrences(code, "cactus::runtime::entt_backend::set_cursor_captured(") == 2);
    CHECK(code.contains("cactus::runtime::entt_backend::set_cursor_captured(true)"));
    CHECK(code.contains("cactus::runtime::entt_backend::set_cursor_captured(false)"));
    CHECK(!code.contains("inp.set_cursor_captured"));
    CHECK(!code.contains("std.input.set_cursor_captured"));
}

TEST_CASE("Codegen EnTT: std.physics.flat query calls lower with registry access",
          "[codegen-entt][extern-func][stdlib][physics]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.physics.flat as phys\n"
        "pub event tick:\n"
        "    dt: float\n"
        "pub enum QueryResultKind:\n"
        "    Empty\n"
        "    Hit\n"
        "pub struct QueryContact2D:\n"
        "    other: entity_id\n"
        "    normal: vec2\n"
        "    distance: float\n"
        "    overlap: vec2\n"
        "pub struct QueryResult2D:\n"
        "    kind: QueryResultKind\n"
        "    contact: QueryContact2D\n"
        "pub extern func query_cast_nearest(subject: entity_id, delta: vec2, mask: int, exclude: entity_id) "
        "QueryResult2D\n"
        "pub extern func query_overlap_deepest(subject: entity_id, mask: int, exclude: entity_id) QueryResult2D\n"
        "pub extern func query_overlap_all(subject: entity_id, mask: int, exclude: entity_id) list[QueryContact2D]\n"
        "trait WorldTransform:\n"
        "    var position: vec2\n"
        "    var rotation: float\n"
        "    var scale: vec2\n"
        "trait BoxCollider:\n"
        "    var size: vec2\n"
        "rule QueryProbe:\n"
        "    each:\n"
        "        WorldTransform\n"
        "        BoxCollider\n"
        "    on tick:\n"
        "        let hit = phys.query_cast_nearest(self, vec2(1.0, 0.0), 1, self)\n"
        "        if hit.kind == phys.QueryResultKind.Empty:\n"
        "            let contacts = phys.query_overlap_all(self, 1, self)\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("auto hit = cactus_query_cast_nearest(registry, entity, vec2(1.0F, 0.0F), 1, entity)"));
    CHECK(code.contains("if (hit.kind == ::cactus_gen::QueryResultKind::Empty)"));
    CHECK(code.contains("auto contacts = cactus_query_overlap_all(registry, entity, 1, entity)"));
}

TEST_CASE("Codegen EnTT: hierarchy destroy helper delegates to runtime library", "[codegen-entt][hierarchy]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "trait Parent:\n"
        "    var parent: entity_id\n"
        "pub event tick:\n"
        "    dt: float\n"
        "rule Cleanup:\n"
        "    on tick:\n"
        "        destroy self\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(
        code.contains("cactus::runtime::entt_backend::destroy_entity_recursive(registry, "
                      "cactus::runtime::entt_backend::hierarchy_index<::cactus_gen::Parent>(registry), entity);"));
}

TEST_CASE("Codegen EnTT: render glue brackets frames without inferring generic event dispatch",
          "[codegen-entt][assets]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.render.meshes\n"
        "trait WorldTransform:\n"
        "    var position: vec3\n"
        "    var rotation: quat\n"
        "    var scale: vec3\n"
        "trait Renderer:\n"
        "    let mesh: mesh_id\n"
        "    let material: material_id\n"
        "    var visible: bool\n"
        "    var cast_shadow: bool\n"
        "    var color: color\n"
        "event run\n"
        "extern rule MeshRenderer:\n"
        "    each:\n"
        "        WorldTransform\n"
        "        Renderer\n"
        "    on run:\n"
        "        reads:\n"
        "            WorldTransform\n"
        "            Renderer\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::entt_backend::generated_begin_render();"));
    CHECK(code.contains("cactus::runtime::entt_backend::generated_end_render();"));
    const auto render = generated_function(code, "void generated_render_project");
    CHECK(!render.contains("mesh_renderer_tick(registry);"));
}

TEST_CASE("Codegen EnTT: mesh renderer extern rule binds to backend runtime without user callback",
          "[codegen-entt][assets]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.render.meshes\n"
        "trait WorldTransform:\n"
        "    var position: vec3\n"
        "    var rotation: quat\n"
        "    var scale: vec3\n"
        "trait Renderer:\n"
        "    let mesh: mesh_id\n"
        "    let material: material_id\n"
        "    var visible: bool\n"
        "    var cast_shadow: bool\n"
        "    var color: color\n"
        "event run\n"
        "extern rule MeshRenderer:\n"
        "    each:\n"
        "        WorldTransform\n"
        "        Renderer\n"
        "    on run:\n"
        "        reads:\n"
        "            WorldTransform\n"
        "            Renderer\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::entt_backend::submit_mesh("));
    CHECK(code.contains("renderer_comp.color"));
    CHECK(!code.contains("void mesh_renderer_update("));
}

// Regression coverage for the runtime-side directional-light rewire: codegen
// recognition of DirectionalLightRender (system_emitter.cpp) is independent of
// how the cpp-entt runtime shades the light, so it must still emit exactly one
// register_directional_light call fed by the trait's own fields.
TEST_CASE("Codegen EnTT: directional light render extern rule binds to backend runtime without user callback",
          "[codegen-entt][assets]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.render.meshes\n"
        "trait DirectionalLight:\n"
        "    var direction: vec3\n"
        "    var color: color\n"
        "    var enabled: bool\n"
        "event run\n"
        "extern rule DirectionalLightRender:\n"
        "    each:\n"
        "        DirectionalLight\n"
        "    on run:\n"
        "        reads:\n"
        "            DirectionalLight\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::entt_backend::register_directional_light("));
    CHECK(code.contains("directional_light_comp.direction"));
    CHECK(code.contains("directional_light_comp.color"));
    CHECK(!code.contains("intensity"));
    CHECK(code.contains("directional_light_comp.enabled"));
    CHECK(!code.contains("void directional_light_render_update("));
}

TEST_CASE("Codegen EnTT: std.debug 2D event renderers issue one unconditional raylib call each",
          "[codegen-entt][render][debug-draw]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.debug\n"
        "pub event DrawDebugLine2D:\n"
        "    start: vec2\n"
        "    end: vec2\n"
        "    color: color\n"
        "    thickness: float\n"
        "pub event DrawDebugTriangle2D:\n"
        "    a: vec2\n"
        "    b: vec2\n"
        "    c: vec2\n"
        "    color: color\n"
        "pub event DrawDebugRingOutline2D:\n"
        "    center: vec2\n"
        "    inner_radius: float\n"
        "    outer_radius: float\n"
        "    color: color\n"
        "pub event DrawDebugRectOutline2D:\n"
        "    position: vec2\n"
        "    size: vec2\n"
        "    thickness: float\n"
        "    color: color\n"
        "pub extern rule DrawDebugLine2DRenderer:\n"
        "    on DrawDebugLine2D:\n"
        "        effects:\n"
        "            graphics\n"
        "pub extern rule DrawDebugTriangle2DRenderer:\n"
        "    on DrawDebugTriangle2D:\n"
        "        effects:\n"
        "            graphics\n"
        "pub extern rule DrawDebugRingOutline2DRenderer:\n"
        "    on DrawDebugRingOutline2D:\n"
        "        effects:\n"
        "            graphics\n"
        "pub extern rule DrawDebugRectOutline2DRenderer:\n"
        "    on DrawDebugRectOutline2D:\n"
        "        effects:\n"
        "            graphics\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);

    const auto line_tick = generated_function(code, "void draw_debug_line2_d_renderer_tick");
    CHECK(line_tick.contains("const ::cactus_gen::DrawDebugLine2DEvent& occurrence"));
    CHECK(line_tick.contains("BeginMode2D(cactus::runtime::entt_backend::get_active_camera_2d())"));
    CHECK(line_tick.contains("DrawLineEx(occurrence.start, occurrence.end, occurrence.thickness, occurrence.color)"));
    CHECK(line_tick.contains("EndMode2D()"));
    CHECK(count_occurrences(line_tick, "DrawLineEx(") == 1);

    const auto tri_tick = generated_function(code, "void draw_debug_triangle2_d_renderer_tick");
    CHECK(tri_tick.contains("DrawTriangle(occurrence.a, occurrence.b, occurrence.c, occurrence.color)"));
    CHECK(count_occurrences(tri_tick, "DrawTriangle(") == 1);

    const auto ring_tick = generated_function(code, "void draw_debug_ring_outline2_d_renderer_tick");
    CHECK(
        ring_tick.contains("DrawRing(occurrence.center, occurrence.inner_radius, occurrence.outer_radius, 0.0F, "
                           "360.0F, 32, occurrence.color)"));

    const auto rect_tick = generated_function(code, "void draw_debug_rect_outline2_d_renderer_tick");
    CHECK(rect_tick.contains(".x = occurrence.position.x"));
    CHECK(rect_tick.contains("DrawRectangleLinesEx(cactus_gen_rect, occurrence.thickness, occurrence.color)"));
}

TEST_CASE("Codegen EnTT: std.debug 3D event renderers issue one unconditional raylib call each",
          "[codegen-entt][render][debug-draw]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.debug\n"
        "pub event DrawDebugLine3D:\n"
        "    start: vec3\n"
        "    end: vec3\n"
        "    color: color\n"
        "pub event DrawDebugWireBox3D:\n"
        "    center: vec3\n"
        "    size: vec3\n"
        "    color: color\n"
        "pub event DrawDebugCircle3D:\n"
        "    center: vec3\n"
        "    radius: float\n"
        "    normal: vec3\n"
        "    color: color\n"
        "pub event DrawDebugCube3D:\n"
        "    center: vec3\n"
        "    size: vec3\n"
        "    color: color\n"
        "pub extern rule DrawDebugLine3DRenderer:\n"
        "    on DrawDebugLine3D:\n"
        "        effects:\n"
        "            graphics\n"
        "pub extern rule DrawDebugWireBox3DRenderer:\n"
        "    on DrawDebugWireBox3D:\n"
        "        effects:\n"
        "            graphics\n"
        "pub extern rule DrawDebugCircle3DRenderer:\n"
        "    on DrawDebugCircle3D:\n"
        "        effects:\n"
        "            graphics\n"
        "pub extern rule DrawDebugCube3DRenderer:\n"
        "    on DrawDebugCube3D:\n"
        "        effects:\n"
        "            graphics\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);

    const auto line_tick = generated_function(code, "void draw_debug_line3_d_renderer_tick");
    CHECK(line_tick.contains("const ::cactus_gen::DrawDebugLine3DEvent& occurrence"));
    CHECK(line_tick.contains("begin_mode_3d(cactus::runtime::entt_backend::get_active_camera_3d())"));
    CHECK(line_tick.contains("DrawLine3D(occurrence.start, occurrence.end, occurrence.color)"));
    CHECK(line_tick.contains("end_mode_3d()"));

    const auto box_tick = generated_function(code, "void draw_debug_wire_box3_d_renderer_tick");
    CHECK(box_tick.contains("DrawCubeWiresV(occurrence.center, occurrence.size, occurrence.color)"));

    const auto circle_tick = generated_function(code, "void draw_debug_circle3_d_renderer_tick");
    CHECK(
        circle_tick.contains("DrawCircle3D(occurrence.center, occurrence.radius, occurrence.normal, 90.0F, "
                             "occurrence.color)"));

    const auto cube_tick = generated_function(code, "void draw_debug_cube3_d_renderer_tick");
    CHECK(cube_tick.contains("DrawCubeV(occurrence.center, occurrence.size, occurrence.color)"));
}

TEST_CASE("Codegen EnTT: DebugGrid3D draws the grid only when an EditorCamera3D rig exists",
          "[codegen-entt][stdlib][editor][debug-draw]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.editor\n"
        "pub trait EditorCamera3D:\n"
        "    var focus: vec3\n"
        "event render\n"
        "pub extern rule DebugGrid3D:\n"
        "    each:\n"
        "        EditorCamera3D\n"
        "    on render:\n"
        "        effects:\n"
        "            graphics\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto tick = generated_function(code, "void debug_grid3_d_tick");
    CHECK(tick.contains("registry.view<::cactus_gen::EditorCamera3D>()"));
    CHECK(tick.contains("if (!cactus_gen_has_3d_rig) { return; }"));
    CHECK(tick.contains("DrawGrid(20, 1.0F)"));
}

// editor-screen-ui: same one-event-one-unconditional-handler shape as std.debug (see the
// comment above the std.debug tests) — DrawScreenRect's handler branches only on `filled`
// to pick which single raylib call to issue, still with no view/loop, so the same "N emits
// -> N draws" reasoning holds. Declared and tested independent of std.editor.
TEST_CASE("Codegen EnTT: std.ui DrawScreenRect renderer draws filled or outline based on the occurrence",
          "[codegen-entt][render][screen-ui]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.ui\n"
        "pub event DrawScreenRect:\n"
        "    position: vec2\n"
        "    size: vec2\n"
        "    color: color\n"
        "    filled: bool\n"
        "    thickness: float\n"
        "pub extern rule DrawScreenRectRenderer:\n"
        "    on DrawScreenRect:\n"
        "        effects:\n"
        "            graphics\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto tick = generated_function(code, "void draw_screen_rect_renderer_tick");
    CHECK(tick.contains("const ::cactus_gen::DrawScreenRectEvent& occurrence"));
    CHECK(tick.contains(".x = occurrence.position.x"));
    CHECK(tick.contains(".width = occurrence.size.x"));
    CHECK(tick.contains("if (occurrence.filled)"));
    CHECK(tick.contains("DrawRectangleRec(cactus_gen_rect, occurrence.color)"));
    CHECK(tick.contains("DrawRectangleLinesEx(cactus_gen_rect, occurrence.thickness, occurrence.color)"));
    // Screen-space: no camera-mode wrapping (world-space std.debug primitives get one).
    CHECK(!tick.contains("BeginMode2D"));
    CHECK(!tick.contains("BeginMode3D"));
}

TEST_CASE("Codegen EnTT: model renderer extern rule binds to backend runtime without user callback",
          "[codegen-entt][assets][dsl-model-assets]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.render.models\n"
        "trait WorldTransform:\n"
        "    var position: vec3\n"
        "    var rotation: quat\n"
        "    var scale: vec3\n"
        "trait ModelRenderer:\n"
        "    let model: model_id\n"
        "    var visible: bool\n"
        "    var cast_shadow: bool\n"
        "    var color: color = #FFFFFFFF\n"
        "event run\n"
        "extern rule ModelRender:\n"
        "    each:\n"
        "        WorldTransform\n"
        "        ModelRenderer\n"
        "    on run:\n"
        "        reads:\n"
        "            WorldTransform\n"
        "            ModelRenderer\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::entt_backend::submit_model("));
    CHECK(code.contains("model_renderer_comp.cast_shadow, model_renderer_comp.color);"));
    CHECK(!code.contains("void model_render_update("));
    // No ModelAnimator trait in the program: the plain submission path only.
    CHECK(!code.contains("try_get<ModelAnimator>"));
}

TEST_CASE("Codegen EnTT: model animation extern adapter advances time without inferred update dispatch",
          "[codegen-entt][assets][dsl-model-animation]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.render.models\n"
        "trait ModelRenderer:\n"
        "    let model: model_id\n"
        "    var visible: bool\n"
        "    var cast_shadow: bool\n"
        "    var color: color = #FFFFFFFF\n"
        "trait ModelAnimator:\n"
        "    var clip: int\n"
        "    var playing: bool\n"
        "    var speed: float\n"
        "    var time: float\n"
        "event run\n"
        "extern rule ModelAnimation:\n"
        "    each:\n"
        "        ModelRenderer\n"
        "        ModelAnimator\n"
        "    on run:\n"
        "        reads:\n"
        "            ModelRenderer\n"
        "        writes:\n"
        "            ModelAnimator\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto tick = generated_function(code, "void model_animation_tick");
    CHECK(tick.contains("registry.view<::cactus_gen::ModelRenderer, ::cactus_gen::ModelAnimator>()"));
    CHECK(tick.contains("if (!model_animator_comp.playing)"));
    CHECK(tick.contains("float time = model_animator_comp.time + (kFixedDt * model_animator_comp.speed);"));
    CHECK(tick.contains("cactus::runtime::entt_backend::model_animation_duration("));
    CHECK(tick.contains("time = std::fmod(time, duration);"));
    CHECK(tick.contains("model_animator_comp.time = time;"));

    // The adapter owns time advancement, but a generic event name no longer
    // causes the backend to infer update or render scheduling.
    const auto update = generated_function(code, "void generated_update_project");
    CHECK(!update.contains("model_animation_tick(registry);"));
    const auto render = generated_function(code, "void generated_render_project");
    CHECK(!render.contains("model_animation_tick"));
}

TEST_CASE("Codegen EnTT: model renderer submits animator clip and time when the entity carries one",
          "[codegen-entt][assets][dsl-model-animation]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.render.models\n"
        "trait WorldTransform:\n"
        "    var position: vec3\n"
        "    var rotation: quat\n"
        "    var scale: vec3\n"
        "trait ModelRenderer:\n"
        "    let model: model_id\n"
        "    var visible: bool\n"
        "    var cast_shadow: bool\n"
        "    var color: color = #FFFFFFFF\n"
        "trait ModelAnimator:\n"
        "    var clip: int\n"
        "    var playing: bool\n"
        "    var speed: float\n"
        "    var time: float\n"
        "event run\n"
        "extern rule ModelRender:\n"
        "    each:\n"
        "        WorldTransform\n"
        "        ModelRenderer\n"
        "    on run:\n"
        "        reads:\n"
        "            WorldTransform\n"
        "            ModelRenderer\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto tick = generated_function(code, "void model_render_tick");
    // Animated entities go through the extended submit_model signature...
    CHECK(tick.contains("registry.try_get<::cactus_gen::ModelAnimator>(entity)"));
    CHECK(tick.contains("animator->clip, animator->time, model_renderer_comp.color);"));
    // ...while entities without ModelAnimator keep the plain submission.
    CHECK(tick.contains("model_renderer_comp.cast_shadow, model_renderer_comp.color);"));
}

TEST_CASE("Codegen EnTT: screen label extern rule renders window-space text in flat and volume programs",
          "[codegen-entt][assets][dsl-model-animation]") {
    const std::string screen_label_decls =
        "trait ScreenLabel:\n"
        "    var text: string\n"
        "    var position: vec2\n"
        "    var font_size: int\n"
        "    var color: color\n"
        "    var visible: bool\n"
        "event run\n"
        "extern rule ScreenLabelRender:\n"
        "    each:\n"
        "        ScreenLabel\n"
        "    on run:\n"
        "        reads:\n"
        "            ScreenLabel\n";

    const std::string flat_transform =
        "module std.render.text\n"
        "trait WorldTransform:\n"
        "    var position: vec2\n"
        "    var rotation: float\n"
        "    var scale: vec2\n";
    const std::string volume_transform =
        "module std.render.text\n"
        "trait WorldTransform:\n"
        "    var position: vec3\n"
        "    var rotation: quat\n"
        "    var scale: vec3\n";

    for (const auto& transform : {flat_transform, volume_transform}) {
        ProgramNode program;
        auto decorated = full_pipeline(transform + screen_label_decls, program);

        const auto code = CppEnttCodegen::generate(decorated);
        const auto tick = generated_function(code, "void screen_label_render_tick");
        // No WorldTransform in the view and no flavor gating: the same
        // emission serves flat and volume programs (dsl-model-animation D5).
        CHECK(tick.contains("registry.view<::cactus_gen::ScreenLabel>()"));
        CHECK(
            tick.contains("cactus::runtime::entt_backend::submit_screen_label(screen_label_comp.position, "
                          "screen_label_comp.font_size, screen_label_comp.color, screen_label_comp.text, "
                          "screen_label_comp.visible);"));
        CHECK(!tick.contains("(void)registry;"));

        // Generic event names do not imply update or render scheduling. A
        // linked phase graph is the sole source of runtime dispatch order.
        const auto render = generated_function(code, "void generated_render_project");
        CHECK(!render.contains("screen_label_render_tick(registry);"));
        const auto update = generated_function(code, "void generated_update_project");
        CHECK(!update.contains("screen_label_render_tick"));
    }
}

TEST_CASE("Codegen EnTT: std.render.models introspection funcs bind to model-prefixed runtime bridges",
          "[codegen-entt][extern-func][stdlib][dsl-model-animation]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.render.models as models\n"
        "asset Robot: model = \"art/robot.glb\"\n"
        "event tick:\n"
        "    dt: float\n"
        "trait ClipState:\n"
        "    var clips: int\n"
        "    var label: string\n"
        "rule Probe:\n"
        "    each:\n"
        "        ClipState\n"
        "    on tick:\n"
        "        clips = models.animation_count(Robot)\n"
        "        label = models.animation_name(Robot, clips - 1)\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::entt_backend::model_animation_count(Robot)"));
    CHECK(code.contains("cactus::runtime::entt_backend::model_animation_name(Robot, "));
}

TEST_CASE("Codegen EnTT: models.bounds_size binds to the model-prefixed runtime bridge",
          "[codegen-entt][extern-func][stdlib][dynamic-model-spawning]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.render.models as models\n"
        "asset Robot: model = \"art/robot.glb\"\n"
        "event tick:\n"
        "    dt: float\n"
        "trait SizeState:\n"
        "    var height: float\n"
        "rule Probe:\n"
        "    each:\n"
        "        SizeState\n"
        "    on tick:\n"
        "        height = models.bounds_size(Robot).y\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::entt_backend::model_bounds_size(Robot)"));
}

TEST_CASE("Codegen EnTT: on load handler runs via a one-shot boot activation before the frame loop",
          "[codegen-entt][dsl-scene-loading][dynamic-model-spawning][graph-driven-lifecycle-events]") {
    ProgramNode program;
    // `pub event load` stands in for the std.core lifecycle declaration the
    // multi-module pipeline links in; the single-module analyzer needs it to
    // accept `on load:`. `frame` + `phase tick` make this a graph-driven
    // program (boot/teardown activations are scoped to graph_driven_frame).
    auto decorated = full_pipeline(
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "pub event load\n"
        "trait Marker\n"
        "trait Position:\n"
        "    var x: float = 0.0\n"
        "template Enemy:\n"
        "    Position\n"
        "entity Bootstrap:\n"
        "    Marker\n"
        "rule SpawnEnemies:\n"
        "    each:\n"
        "        Marker\n"
        "    on load:\n"
        "        spawn Enemy:\n"
        "            Position:\n"
        "                x = 1.0\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);

    CHECK(count_occurrences(code, "struct loadEvent") == 1);

    // The compatibility hook remains inert; the boot activation (emitted
    // inline in main()) is what actually dispatches to the handler.
    const auto load_hook = generated_function(code, "void generated_load_project");
    CHECK(!load_hook.contains("spawn_enemies_load"));

    // main() startup order: init project, then the (inert) load hook call,
    // then the boot activation itself — inject the load occurrence, run its
    // cascade, commit — all before the frame loop begins.
    const auto main_start = code.find("int main() try {");
    REQUIRE(main_start != std::string::npos);
    const auto main_end = code.find("#endif  // CACTUS_GENERATED_NO_MAIN", main_start);
    REQUIRE(main_end != std::string::npos);
    const auto main_fn = code.substr(main_start, main_end - main_start);

    const auto init_pos      = main_fn.find("generated_init_project(registry);");
    const auto load_call_pos = main_fn.find("generated_load_project(registry);");
    const auto boundary_pos  = main_fn.find("generated_run_boundary_activation(registry, ::cactus_gen::loadEvent{});");
    const auto loop_pos      = main_fn.find("while (!WindowShouldClose())");
    REQUIRE(init_pos != std::string::npos);
    REQUIRE(load_call_pos != std::string::npos);
    REQUIRE(boundary_pos != std::string::npos);
    REQUIRE(loop_pos != std::string::npos);
    CHECK(init_pos < load_call_pos);
    CHECK(load_call_pos < boundary_pos);
    CHECK(boundary_pos < loop_pos);
    check_boundary_activation_order(code);
}

TEST_CASE("Codegen EnTT: the main loop leaves after a frame that requested quit, then unloads once",
          "[codegen-entt][stdlib-application-lifecycle]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "pub event unload\n"
        "trait Pos:\n"
        "    var x: float = 0.0\n"
        "entity Thing:\n"
        "    Pos\n"
        "rule Move:\n"
        "    each:\n"
        "        Pos\n"
        "    on tick:\n"
        "        x = x + tick.dt\n"
        "    on unload:\n"
        "        x = 0.0\n",
        program);

    const auto code       = CppEnttCodegen::generate(decorated);
    const auto main_start = code.find("int main() try {");
    REQUIRE(main_start != std::string::npos);
    const auto main_fn = code.substr(main_start, code.find("#endif  // CACTUS_GENERATED_NO_MAIN", main_start) - main_start);

    const auto end_drawing = main_fn.find("EndDrawing();");
    const auto quit_check  = main_fn.find("if (cactus::runtime::entt_backend::quit_requested()) {");
    const auto unload      = main_fn.find("generated_run_boundary_activation(registry, ::cactus_gen::unloadEvent{});");
    const auto close       = main_fn.find("CloseWindow();");
    REQUIRE(end_drawing != std::string::npos);
    REQUIRE(quit_check != std::string::npos);
    REQUIRE(unload != std::string::npos);
    CHECK(end_drawing < quit_check);
    CHECK(quit_check < unload);
    CHECK(unload < close);
    CHECK(count_occurrences(main_fn, "unloadEvent{}") == 1);
}

TEST_CASE("Codegen EnTT: programs without a load handler emit no boot activation",
          "[codegen-entt][dsl-scene-loading][dynamic-model-spawning][graph-driven-lifecycle-events]") {
    ProgramNode program;
    // `load` is declared (as it would be via a real `use std.core`) but no
    // rule handles it — the boot activation must not be emitted even though
    // the program is otherwise graph-driven.
    auto decorated = full_pipeline(
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "pub event load\n"
        "trait Pos:\n"
        "    var x: float = 0.0\n"
        "rule Move:\n"
        "    each:\n"
        "        Pos\n"
        "    on tick:\n"
        "        x = x + tick.dt\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);

    // The event is declared and still gets a struct + dispatch overload
    // (mirrors a real program linking std.core), but nothing consumes it.
    CHECK(count_occurrences(code, "struct loadEvent") == 1);

    // The hook is still exported so main() and no-main hosts can call it.
    const auto load_hook = generated_function(code, "void generated_load_project");
    CHECK(load_hook.contains("(void)registry;"));

    const auto main_start = code.find("int main() try {");
    REQUIRE(main_start != std::string::npos);
    const auto main_end = code.find("#endif  // CACTUS_GENERATED_NO_MAIN", main_start);
    REQUIRE(main_end != std::string::npos);
    const auto main_fn = code.substr(main_start, main_end - main_start);

    CHECK(!main_fn.contains("generated_dispatch_event(registry, ::cactus_gen::loadEvent{});"));

    // init -> load hook -> frame loop, with nothing injected between them.
    const auto init_pos      = main_fn.find("generated_init_project(registry);");
    const auto load_call_pos = main_fn.find("generated_load_project(registry);");
    const auto loop_pos      = main_fn.find("while (!WindowShouldClose())");
    REQUIRE(init_pos != std::string::npos);
    REQUIRE(load_call_pos != std::string::npos);
    REQUIRE(loop_pos != std::string::npos);
    CHECK(init_pos < load_call_pos);
    CHECK(load_call_pos < loop_pos);
}

TEST_CASE("Codegen EnTT: on unload handler runs via a one-shot teardown activation after the frame loop",
          "[codegen-entt][dsl-scene-loading][graph-driven-lifecycle-events]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "pub event unload\n"
        "trait Marker\n"
        "entity Bootstrap:\n"
        "    Marker\n"
        "rule SceneCleanup:\n"
        "    each:\n"
        "        Marker\n"
        "    on unload:\n"
        "        destroy\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);

    CHECK(count_occurrences(code, "struct unloadEvent") == 1);

    const auto main_start = code.find("int main() try {");
    REQUIRE(main_start != std::string::npos);
    const auto main_end = code.find("#endif  // CACTUS_GENERATED_NO_MAIN", main_start);
    REQUIRE(main_end != std::string::npos);
    const auto main_fn = code.substr(main_start, main_end - main_start);

    // Teardown order: frame loop exits, then the unload activation (inject,
    // cascade, commit), then CloseWindow().
    const auto loop_pos        = main_fn.find("while (!WindowShouldClose())");
    const auto end_drawing_pos = main_fn.find("EndDrawing();");
    const auto boundary_pos = main_fn.find("generated_run_boundary_activation(registry, ::cactus_gen::unloadEvent{});");
    const auto close_pos       = main_fn.find("CloseWindow();");
    REQUIRE(loop_pos != std::string::npos);
    REQUIRE(end_drawing_pos != std::string::npos);
    REQUIRE(boundary_pos != std::string::npos);
    REQUIRE(close_pos != std::string::npos);
    CHECK(loop_pos < end_drawing_pos);
    CHECK(end_drawing_pos < boundary_pos);
    CHECK(boundary_pos < close_pos);
    check_boundary_activation_order(code);
}

TEST_CASE("Codegen EnTT: programs without an unload handler emit no teardown activation",
          "[codegen-entt][dsl-scene-loading][graph-driven-lifecycle-events]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "pub event unload\n"
        "trait Pos:\n"
        "    var x: float = 0.0\n"
        "rule Move:\n"
        "    each:\n"
        "        Pos\n"
        "    on tick:\n"
        "        x = x + tick.dt\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);

    CHECK(count_occurrences(code, "struct unloadEvent") == 1);

    const auto main_start = code.find("int main() try {");
    REQUIRE(main_start != std::string::npos);
    const auto main_end = code.find("#endif  // CACTUS_GENERATED_NO_MAIN", main_start);
    REQUIRE(main_end != std::string::npos);
    const auto main_fn = code.substr(main_start, main_end - main_start);

    CHECK(!main_fn.contains("generated_dispatch_event(registry, ::cactus_gen::unloadEvent{});"));

    const auto loop_pos  = main_fn.find("while (!WindowShouldClose())");
    const auto close_pos = main_fn.find("CloseWindow();");
    REQUIRE(loop_pos != std::string::npos);
    REQUIRE(close_pos != std::string::npos);
    CHECK(loop_pos < close_pos);
}

TEST_CASE("Codegen EnTT: a deferred internal event runs as its own activation with its target",
          "[codegen-entt][graph-driven-lifecycle-events]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "event ping\n"
        "trait Pos:\n"
        "    var x: float = 0.0\n"
        "rule Pong:\n"
        "    each:\n"
        "        Pos\n"
        "    on ping:\n"
        "        x = x + 1.0\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);

    const auto root_fn = generated_function(
        code, "void generated_process_root_event(entt::registry& registry, const ::cactus_gen::pingEvent& root_event");
    CHECK(root_fn.contains("std::optional<entt::entity> target"));
    const auto guard    = root_fn.find("if (target.has_value() && !registry.valid(*target)) {");
    const auto dispatch = root_fn.find("generated_dispatch_event(registry, root_event, target);");
    const auto drain    = root_fn.find("generated_drain_event_cascade(registry);");
    const auto commit   = root_fn.find("generated_commit_activation(registry);");
    REQUIRE(guard != std::string::npos);
    REQUIRE(dispatch != std::string::npos);
    REQUIRE(drain != std::string::npos);
    REQUIRE(commit != std::string::npos);
    CHECK(guard < dispatch);
    CHECK(dispatch < drain);
    CHECK(drain < commit);

    const auto drain_fn = generated_function(code, "void generated_drain_external_events");
    CHECK(drain_fn.contains("generated_process_root_event(registry, occurrence, queued.target);"));

    // Every event has a real processor, so no silent no-op fallback remains.
    CHECK(!code.contains("void generated_process_root_event(entt::registry&, const Occurrence&) {}"));
}

static const std::string& lifecycle_program_prefix() {
    static const std::string value =
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "pub event load\n"
        "trait Enemy\n"
        "trait Dying:\n"
        "    var elapsed: float = 0.0\n"
        "trait Burning:\n"
        "    var intensity: float = 1.0\n"
        "trait Unwatched\n";
    return value;
}

TEST_CASE("Codegen EnTT: a program without lifecycle triggers emits no tracking code",
          "[codegen-entt][trait-lifecycle]") {
    ProgramNode program;
    auto decorated = full_pipeline(lifecycle_program_prefix() +
                                       "rule Move:\n"
                                       "    each:\n"
                                       "        Dying\n"
                                       "    on tick:\n"
                                       "        elapsed = elapsed + tick.dt\n",
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);

    const auto commit_fn = generated_function(code, "void generated_commit_activation");
    CHECK(commit_fn.contains("commit_activation(activation, registry, &generated_drain_event_cascade);"));
    CHECK(!code.contains("LifecycleTrackers"));
    CHECK(!code.contains("TraitAdded"));
    CHECK(!code.contains("TraitRemoved"));
    CHECK(!code.contains("deliver_arrivals"));
}

TEST_CASE("Codegen EnTT: on added tracks only the watched trait and dispatches to the target",
          "[codegen-entt][trait-lifecycle]") {
    ProgramNode program;
    auto decorated = full_pipeline(lifecycle_program_prefix() +
                                       "rule StartDying:\n"
                                       "    each:\n"
                                       "        Enemy\n"
                                       "    on added Dying as dying:\n"
                                       "        dying.elapsed = 0.0\n",
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);

    const auto trackers_pos = code.find("LifecycleTrackers<");
    REQUIRE(trackers_pos != std::string::npos);
    const auto trackers_decl = code.substr(trackers_pos, code.find('>', trackers_pos) - trackers_pos + 1);
    CHECK(trackers_decl.contains("Dying"));
    CHECK(!trackers_decl.contains("Burning"));
    CHECK(!trackers_decl.contains("Enemy"));
    CHECK(!trackers_decl.contains("Unwatched"));

    const auto occurrence_pos = code.find("using EventOccurrence = std::variant<");
    REQUIRE(occurrence_pos != std::string::npos);
    const auto occurrence_decl = code.substr(occurrence_pos, code.find(";\n", occurrence_pos) - occurrence_pos);
    CHECK(occurrence_decl.contains("TraitAdded<::cactus_gen::Dying>"));
    CHECK(occurrence_decl.contains("TraitRemoved<::cactus_gen::Dying>"));
    CHECK(!occurrence_decl.contains("Burning"));

    const auto commit_fn = generated_function(code, "void generated_commit_activation");
    CHECK(commit_fn.contains("generated_lifecycle_trackers()"));

    const auto dispatch_fn =
        generated_function(code,
                           "void generated_dispatch_event(entt::registry& registry, const "
                           "cactus::runtime::entt_backend::TraitAdded<::cactus_gen::Dying>& occurrence");
    CHECK(dispatch_fn.contains("(registry, occurrence, target);"));

    const auto root_fn =
        generated_function(code,
                           "void generated_process_root_event(entt::registry& registry, const "
                           "cactus::runtime::entt_backend::TraitAdded<::cactus_gen::Dying>& root_event");
    CHECK(root_fn.contains("generated_dispatch_event(registry, root_event, target);"));

    // The handler runs only for its recipient, with the trait in its selection and the alias bound.
    const auto handler_fn = generated_function(code, "void start_dying_on(entt::registry& registry");
    CHECK(handler_fn.contains("cactus_recipient.has_value()"));
    CHECK(handler_fn.contains("registry.all_of<::cactus_gen::Enemy, ::cactus_gen::Dying>(entity)"));
    CHECK(handler_fn.contains("auto& dying = dying_comp;"));
    CHECK(!handler_fn.contains("registry.view<"));
}

TEST_CASE("Codegen EnTT: on removed binds the snapshot and excludes the trait", "[codegen-entt][trait-lifecycle]") {
    ProgramNode program;
    auto decorated = full_pipeline(lifecycle_program_prefix() +
                                       "rule StopBurning:\n"
                                       "    on removed Burning as old:\n"
                                       "        let heat = old.intensity\n",
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);

    const auto handler_fn = generated_function(code, "void stop_burning_on(entt::registry& registry");
    CHECK(handler_fn.contains("TraitRemoved<::cactus_gen::Burning>& cactus_trigger"));
    CHECK(handler_fn.contains("cactus_recipient.has_value()"));
    CHECK(handler_fn.contains("!registry.any_of<::cactus_gen::Burning>(entity)"));
    CHECK(handler_fn.contains("const auto& old = "));
    CHECK(handler_fn.contains(".old;"));
    CHECK(handler_fn.contains("old.intensity"));
    CHECK(!handler_fn.contains("registry.view<"));
}

TEST_CASE("Codegen EnTT: the startup arrival activation runs after init and before load",
          "[codegen-entt][trait-lifecycle]") {
    const auto program_with = [](const std::string& trigger) {
        ProgramNode program;
        auto decorated = full_pipeline(lifecycle_program_prefix() +
                                           "entity Boss:\n"
                                           "    Enemy\n"
                                           "    Dying\n"
                                           "rule React:\n"
                                           "    each:\n"
                                           "        Enemy\n"
                                           "    on " +
                                           trigger +
                                           ":\n"
                                           "        let x = 1\n"
                                           "rule Boot:\n"
                                           "    each:\n"
                                           "        Enemy\n"
                                           "    on load:\n"
                                           "        let y = 1\n",
                                       program);
        return CppEnttCodegen::generate(decorated);
    };

    SECTION("an on added trigger emits the arrival activation") {
        const auto code    = program_with("added Dying");
        const auto load_fn = generated_function(code, "void generated_load_project(entt::registry& registry)");
        const auto active  = load_fn.find("activation.active = true;");
        const auto arrive  = load_fn.find("generated_lifecycle_trackers().deliver_arrivals(");
        const auto drain   = load_fn.find("generated_drain_event_cascade(registry);");
        const auto commit  = load_fn.find("generated_commit_activation(registry);");
        REQUIRE(active != std::string::npos);
        REQUIRE(arrive != std::string::npos);
        REQUIRE(drain != std::string::npos);
        REQUIRE(commit != std::string::npos);
        CHECK(active < arrive);
        CHECK(arrive < drain);
        CHECK(drain < commit);

        const auto main_start = code.find("int main() try {");
        REQUIRE(main_start != std::string::npos);
        const auto main_fn   = code.substr(main_start, code.find("#endif  // CACTUS_GENERATED_NO_MAIN", main_start) - main_start);
        const auto init_call = main_fn.find("generated_init_project(registry);");
        const auto load_call = main_fn.find("generated_load_project(registry);");
        const auto load_evt  = main_fn.find("generated_run_boundary_activation(registry, ::cactus_gen::loadEvent{});");
        REQUIRE(init_call != std::string::npos);
        REQUIRE(load_call != std::string::npos);
        REQUIRE(load_evt != std::string::npos);
        CHECK(init_call < load_call);
        CHECK(load_call < load_evt);

        const auto init_fn = generated_function(code, "void generated_init_project(entt::registry& registry)");
        CHECK(init_fn.contains("generated_connect_lifecycle_trackers(registry);"));
    }

    SECTION("only an on removed trigger emits no arrival activation") {
        const auto code    = program_with("removed Dying");
        const auto load_fn = generated_function(code, "void generated_load_project(entt::registry& registry)");
        CHECK(!load_fn.contains("deliver_arrivals"));
        CHECK(code.contains("LifecycleTrackers<"));
    }
}

TEST_CASE("Codegen EnTT: generated init registers declared mesh and material assets", "[codegen-entt][assets]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "asset BlueCubeMesh: mesh = \"models/blue_cube.mesh\"\n"
        "asset BlueCubeMaterial: material = \"materials/blue_cube.mat\"\n"
        "trait Marker\n"
        "entity Cube:\n"
        "    Marker\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(
        code.contains("shared_asset_registry().register_mesh(BlueCubeMesh, \"models/blue_cube.mesh\", "
                      "static_cast<int>(BlueCubeMesh));"));
    CHECK(
        code.contains("shared_asset_registry().register_material(BlueCubeMaterial, \"materials/blue_cube.mat\", "
                      "static_cast<int>(BlueCubeMaterial));"));
}

TEST_CASE("Codegen EnTT: generated init registers declared model assets", "[codegen-entt][assets][dsl-model-assets]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "asset Robot: model = \"art/robot.glb\"\n"
        "trait Marker\n"
        "entity Bot:\n"
        "    Marker\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(
        code.contains("shared_asset_registry().register_model(Robot, \"art/robot.glb\", "
                      "static_cast<int>(Robot));"));
}

TEST_CASE("Codegen EnTT: asset paths resolve relative to the declaring module directory",
          "[codegen-entt][assets][dsl-model-assets]") {
    ProgramNode program;
    auto decorated = full_pipeline_from_file(
        "asset Robot: model = \"art/robot.glb\"\n"
        "asset PlayerMesh: mesh = \"../shared/player.mesh\"\n"
        "trait Marker\n"
        "entity Bot:\n"
        "    Marker\n",
        "examples/robot/game.cactus",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(
        code.contains("shared_asset_registry().register_model(Robot, \"examples/robot/art/robot.glb\", "
                      "static_cast<int>(Robot));"));
    CHECK(
        code.contains("shared_asset_registry().register_mesh(PlayerMesh, \"examples/shared/player.mesh\", "
                      "static_cast<int>(PlayerMesh));"));
}

TEST_CASE("Codegen EnTT: imported pub asset keeps its declaring module's path base",
          "[codegen-entt][assets][dsl-model-assets]") {
    // Mirrors the multi-module pipeline: the merged codegen AST holds each
    // module's declarations with their original source locations, so an asset
    // imported from module A resolves against A's directory, not the importer's.
    ErrorReporter errors;
    Lexer lexer_a("module shared\npub asset SharedModel: model = \"art/m.glb\"\n", "mods/shared/assets.cactus", errors);
    Parser parser_a(lexer_a.tokenize(), errors);
    auto prog_a = parser_a.parse_program();
    REQUIRE_FALSE(errors.has_errors());

    Lexer lexer_b(
        "module game\n"
        "trait Marker\n"
        "entity Bot:\n"
        "    Marker\n",
        "game/main.cactus",
        errors);
    Parser parser_b(lexer_b.tokenize(), errors);
    auto merged = parser_b.parse_program();
    REQUIRE_FALSE(errors.has_errors());
    for (auto& decl : prog_a.declarations) {
        if (!std::holds_alternative<ModuleNode>(decl)) {
            merged.declarations.push_back(std::move(decl));
        }
    }

    SemanticAnalyzer analyzer(errors);
    auto decorated = analyzer.analyze(merged);
    REQUIRE_FALSE(errors.has_errors());

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(
        code.contains("shared_asset_registry().register_model(SharedModel, \"mods/shared/art/m.glb\", "
                      "static_cast<int>(SharedModel));"));
}

TEST_CASE("Codegen EnTT: entity creation from unit", "[codegen-entt]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "trait Pos:\n"
        "    var x: float\n"
        "    var y: float\n"
        "trait Health:\n"
        "    var hp: int\n"
        "entity Player:\n"
        "    Pos\n"
        "    Health\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("create_player"));
    CHECK(code.contains("cactus::runtime::entt_backend::create_entity(registry)"));
    CHECK(code.contains("registry.emplace<::cactus_gen::Pos>"));
    CHECK(code.contains("registry.emplace<::cactus_gen::Health>"));
}

TEST_CASE("Codegen EnTT: composed unit creation uses flattened template traits",
          "[codegen-entt][template-composition]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "trait Health:\n"
        "    var hp: int = 1\n"
        "    var armor: int = 0\n"
        "trait Patrol:\n"
        "    var speed: float = 0.0\n"
        "trait Persistent\n"
        "template EnemyBase:\n"
        "    Health:\n"
        "        hp = 3\n"
        "    Persistent\n"
        "template WalkerEnemy:\n"
        "    use EnemyBase\n"
        "    Health:\n"
        "        armor = 5\n"
        "    Patrol:\n"
        "        speed = 2.0\n"
        "entity Walker1:\n"
        "    use WalkerEnemy\n"
        "    Health:\n"
        "        hp = 4\n",
        program);

    const auto code    = CppEnttCodegen::generate(decorated);
    const auto unit_fn = generated_function(code, "entt::entity create_walker1");

    CHECK(count_occurrences(unit_fn, "registry.emplace<::cactus_gen::Health>(entity, component);") == 1);
    CHECK(count_occurrences(unit_fn, "registry.emplace<::cactus_gen::Patrol>(entity, component);") == 1);
    CHECK(count_occurrences(unit_fn, "registry.emplace<::cactus_gen::Persistent>(entity);") == 1);
    CHECK(unit_fn.contains("component.hp"));
    CHECK(unit_fn.contains("= 4;"));
    CHECK(unit_fn.contains("component.armor"));
    CHECK(unit_fn.contains("= 5;"));
    CHECK(unit_fn.contains("component.speed"));
    CHECK(unit_fn.contains("= 2.0F;"));
}

TEST_CASE("Codegen EnTT: spawn of composed template constructs flattened traits once",
          "[codegen-entt][template-composition]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "trait Health:\n"
        "    var hp: int = 1\n"
        "    var armor: int = 0\n"
        "trait Patrol:\n"
        "    var speed: float = 0.0\n"
        "template EnemyBase:\n"
        "    Health:\n"
        "        hp = 3\n"
        "template WalkerEnemy:\n"
        "    use EnemyBase\n"
        "    Patrol:\n"
        "        speed = 2.0\n"
        "rule Spawner:\n"
        "    on tick:\n"
        "        spawn WalkerEnemy:\n"
        "            Health:\n"
        "                armor = 7\n",
        program);

    const auto code        = CppEnttCodegen::generate(decorated);
    const auto template_fn = generated_function(code, "entt::entity create_walker_enemy");
    const auto system_fn   = generated_function(code, "void spawner_on");

    CHECK(count_occurrences(template_fn, "registry.emplace<::cactus_gen::Health>(entity, component);") == 1);
    CHECK(count_occurrences(template_fn, "registry.emplace<::cactus_gen::Patrol>(entity, component);") == 1);
    CHECK(template_fn.contains("component.hp"));
    CHECK(template_fn.contains("= 3;"));
    CHECK(template_fn.contains("component.speed"));
    CHECK(template_fn.contains("= 2.0F;"));

    const auto spawned_name = extract_temp_name(system_fn, "cactus_gen_spawned_");
    REQUIRE_FALSE(spawned_name.empty());
    const auto existing_name = extract_temp_name(system_fn, "cactus_gen_existing_");
    REQUIRE_FALSE(existing_name.empty());
    const auto override_name = extract_temp_name(system_fn, "cactus_gen_override_value_");
    REQUIRE_FALSE(override_name.empty());

    CHECK(system_fn.contains("auto " + spawned_name + " = ::cactus_gen::detail::create_walker_enemy(registry);"));
    CHECK(system_fn.contains("auto* " + existing_name + " = registry.try_get<::cactus_gen::Health>(" + spawned_name +
                             ");"));
    CHECK(system_fn.contains("auto " + override_name + " = " + existing_name + " ? *" + existing_name +
                             " : ::cactus_gen::Health{};"));
    CHECK(system_fn.contains(override_name + ".armor = 7;"));
    CHECK(system_fn.contains("registry.emplace_or_replace<::cactus_gen::Health>(" + spawned_name + ", " +
                             override_name + ");"));
}

TEST_CASE("Codegen EnTT: spawn expression of composed template returns created entity",
          "[codegen-entt][template-composition]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "trait Health:\n"
        "    var hp: int = 1\n"
        "trait Patrol:\n"
        "    var speed: float = 0.0\n"
        "template EnemyBase:\n"
        "    Health:\n"
        "        hp = 3\n"
        "template WalkerEnemy:\n"
        "    use EnemyBase\n"
        "    Patrol:\n"
        "        speed = 2.0\n"
        "rule Spawner:\n"
        "    on tick:\n"
        "        let spawned = spawn WalkerEnemy:\n"
        "            Patrol:\n"
        "                speed = 3.0\n",
        program);

    const auto code      = CppEnttCodegen::generate(decorated);
    const auto system_fn = generated_function(code, "void spawner_on");

    // The outer `let spawned = ...` binding keeps its user-authored name unmangled; the inner
    // spawn-expression temporary (same textual name, previously a genuine shadowing collision)
    // is now mangled precisely so it cannot alias the user's own `spawned` variable.
    const auto inner_spawned_name = extract_temp_name(system_fn, "cactus_gen_spawned_");
    REQUIRE_FALSE(inner_spawned_name.empty());
    const auto existing_name = extract_temp_name(system_fn, "cactus_gen_existing_");
    REQUIRE_FALSE(existing_name.empty());
    const auto override_name = extract_temp_name(system_fn, "cactus_gen_override_value_");
    REQUIRE_FALSE(override_name.empty());

    CHECK(system_fn.contains("auto spawned = ([&]()"));
    CHECK(system_fn.contains("auto " + inner_spawned_name + " = ::cactus_gen::detail::create_walker_enemy(registry);"));
    CHECK(system_fn.contains("auto* " + existing_name + " = registry.try_get<::cactus_gen::Patrol>(" +
                             inner_spawned_name + ");"));
    CHECK(system_fn.contains(override_name + ".speed = 3.0F;"));
    CHECK(system_fn.contains("return " + inner_spawned_name + ";"));
}

TEST_CASE("Codegen EnTT: add/remove trait statements", "[codegen-entt]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "trait Frozen\n"
        "trait Stunned:\n"
        "    var duration: float = 0.0\n"
        "trait Position:\n"
        "    var x: float = 0.0\n"
        "rule Freeze:\n"
        "    each:\n"
        "        Position\n"
        "    on tick:\n"
        "        add Frozen\n"
        "        add Stunned:\n"
        "            duration = 2.0\n"
        "        remove Frozen\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code             = EnttSystemEmitter::emit_system(*sys, decorated);
            const auto value_name = extract_temp_name(code, "cactus_gen_value_");
            REQUIRE_FALSE(value_name.empty());
            CHECK(code.contains("registry.emplace_or_replace<::cactus_gen::Frozen>(entity)"));
            CHECK(code.contains("registry.emplace_or_replace<::cactus_gen::Stunned>(entity, " + value_name + ")"));
            CHECK(code.contains("registry.remove<::cactus_gen::Frozen>(entity)"));
        }
    }
}

TEST_CASE("Codegen EnTT: add builds a whole value, whatever the target carries", "[codegen-entt][add-replaces]") {
    const std::string body =
        "trait Badge:\n"
        "    var a: int = 1\n"
        "    var b: int = 2\n"
        "trait Rank:\n"
        "    let level: int in range(0, 4)\n"
        "    let stars: int = 0\n"
        "rule Give:\n"
        "    each: Badge\n"
        "    on tick:\n"
        "        add Badge:\n"
        "            a = 5\n"
        "        add Rank:\n"
        "            level = 3\n";
    const auto check = [](const std::string& code) {
        CHECK(code.contains(".a = "));
        CHECK(code.contains(".level = "));
        CHECK_FALSE(code.contains("cactus_gen_existing_"));
    };
    SECTION("deferred to the commit") {
        ProgramNode program;
        const auto decorated = full_pipeline(lifecycle_program_prefix() + body, program);
        check(CppEnttCodegen::generate(decorated));
    }
    SECTION("applied at once") {
        ProgramNode program;
        const auto decorated = full_pipeline("event tick:\n    dt: float\n" + body, program);
        check(CppEnttCodegen::generate(decorated));
    }
}

TEST_CASE("Codegen EnTT: cross-entity add/remove/destroy use validity guards", "[codegen-entt][entity-id]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event Collision:\n"
        "    other: entity_id\n"
        "trait Frozen\n"
        "rule Cleanup:\n"
        "    on Collision as c:\n"
        "        add Frozen to c.other\n"
        "        remove Frozen from c.other\n"
        "        destroy c.other\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("if (registry.valid(c.other))"));
            CHECK(code.contains("registry.emplace_or_replace<::cactus_gen::Frozen>(c.other)"));
            CHECK(code.contains("registry.remove<::cactus_gen::Frozen>(c.other)"));
            CHECK(code.contains("cactus_destroy_entity_recursive(registry, c.other)"));
        }
    }
}

TEST_CASE("Codegen EnTT: targeted emit uses validity guard", "[codegen-entt][entity-id]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event Hit:\n"
        "    amount: int\n"
        "event Collision:\n"
        "    other: entity_id\n"
        "rule Combat:\n"
        "    on Collision as c:\n"
        "        emit Hit to c.other:\n"
        "            amount = 1\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("if (registry.valid(c.other))"));
            // Buffer identifier is built from the canonical event type name (HitEvent), not
            // the raw source spelling, so cross-module dotted emit names (e.g. "std.debug.Foo")
            // never leak a dot into a C++ identifier.
            CHECK(code.contains("HitEvent_buffer.push_back({.amount = 1})"));
        }
    }
}

TEST_CASE("Codegen EnTT: exists compiles to registry.valid", "[codegen-entt][entity-id]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event Collision:\n"
        "    other: entity_id\n"
        "rule Combat:\n"
        "    on Collision as c:\n"
        "        if exists(c.other):\n"
        "            let x = 1\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("if (registry.valid(c.other))"));
        }
    }
}

// dsl-vector-expressions relies on system_emitter.cpp's existing bare-text
// BinaryExpr/VarAssign lowering needing no changes for vec2/vec3 operands
// (design.md: rewrite_expr already emits "(" + left + " " + op + " " + right
// + ")" / lhs + " " + op + " " + rhs with no per-type dispatch). This
// confirms that lowering is still exactly the bare form once vec2/vec3
// operands are involved - the operators become valid C++ solely because
// common/cactus_runtime.hpp now makes real operators reachable, not because
// codegen changed.
TEST_CASE("Codegen EnTT: vector binary expression and compound assignment lower to bare operator text",
          "[codegen-entt][vector-expressions]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "trait Position:\n"
        "    var pos: vec2\n"
        "trait Motion:\n"
        "    var velocity: vec2\n"
        "rule Move:\n"
        "    each:\n"
        "        Position as p\n"
        "        Motion as m\n"
        "    on tick:\n"
        "        let sum = p.pos + m.velocity\n"
        "        p.pos += m.velocity\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("auto sum = (p.pos + m.velocity);"));
            CHECK(code.contains("p.pos += m.velocity;"));
        }
    }
}

TEST_CASE("Codegen EnTT: trait match is guarded by entity validity", "[codegen-entt][entity-id]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event Collision:\n"
        "    other: entity_id\n"
        "trait Boss:\n"
        "    var stage: int\n"
        "rule Combat:\n"
        "    on Collision as c:\n"
        "        match c.other:\n"
        "            Boss as b =>\n"
        "                let x = b.stage\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code                    = EnttSystemEmitter::emit_system(*sys, decorated);
            const auto match_entity_name = extract_temp_name(code, "cactus_gen_match_entity_");
            REQUIRE_FALSE(match_entity_name.empty());
            CHECK(code.contains("auto " + match_entity_name + " = c.other"));
            CHECK(code.contains("if (registry.valid(" + match_entity_name + "))"));
        }
    }
}

TEST_CASE("Codegen EnTT: trait match emits try_get, all_of, and else", "[codegen-entt][trait-match]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event Collision:\n"
        "    other: entity_id\n"
        "trait Boss:\n"
        "    var stage: int\n"
        "trait Spike\n"
        "rule Combat:\n"
        "    on Collision as c:\n"
        "        match c.other:\n"
        "            Boss as b =>\n"
        "                let x = b.stage\n"
        "            Spike =>\n"
        "                let y = 1\n"
        "            _ =>\n"
        "                let z = 2\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code                    = EnttSystemEmitter::emit_system(*sys, decorated);
            const auto match_entity_name = extract_temp_name(code, "cactus_gen_match_entity_");
            REQUIRE_FALSE(match_entity_name.empty());
            CHECK(code.contains("auto " + match_entity_name + " = c.other"));
            CHECK(code.contains("auto* b = registry.try_get<::cactus_gen::Boss>(" + match_entity_name + ")"));
            CHECK(code.contains("registry.all_of<::cactus_gen::Spike>(" + match_entity_name + ")"));
            CHECK(code.contains("else {"));
        }
    }
}

TEST_CASE("Codegen EnTT: aliased event handler uses alias in signature and body", "[codegen-entt][event-handler]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event step:\n"
        "    dt: float\n"
        "trait Pos:\n"
        "    var x: float\n"
        "rule Move:\n"
        "    each:\n"
        "        Pos\n"
        "    on step as s:\n"
        "        x = x + s.dt\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("const ::cactus_gen::stepEvent& s"));
            CHECK(code.contains("pos_comp.x = (pos_comp.x + s.dt)"));
        }
    }
}

TEST_CASE("Codegen EnTT: marker event handler takes the marker event parameter", "[codegen-entt][event-handler]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event ping\n"
        "trait Pos:\n"
        "    var x: float\n"
        "rule Init:\n"
        "    each:\n"
        "        Pos\n"
        "    on ping:\n"
        "        x = 0.0\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("void init_on(entt::registry& registry, const ::cactus_gen::pingEvent& ping,"));
        }
    }
}

TEST_CASE("Codegen EnTT: trait match without wildcard emits no else", "[codegen-entt][trait-match]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event Collision:\n"
        "    other: entity_id\n"
        "trait Boss:\n"
        "    var stage: int\n"
        "rule Combat:\n"
        "    on Collision as c:\n"
        "        match c.other:\n"
        "            Boss as b =>\n"
        "                let x = b.stage\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code                    = EnttSystemEmitter::emit_system(*sys, decorated);
            const auto match_entity_name = extract_temp_name(code, "cactus_gen_match_entity_");
            REQUIRE_FALSE(match_entity_name.empty());
            CHECK(code.contains("auto* b = registry.try_get<::cactus_gen::Boss>(" + match_entity_name + ")"));
            CHECK(!code.contains("else {"));
        }
    }
}

// Baseline (pre else-if): captures the exact emitted C++ shape for today's
// only way to write a chained condition — `else:` whose body is a single
// nested `if`. The IfStmt lowering recurses generically over else_body, so
// this compiles to doubly-braced `else { if (...) {...} else {...} }`
// rather than a flat `else if` cascade. Section 5 checks a fresh `else if`
// chain compiles to equivalent behavior against this capture.
TEST_CASE("Codegen EnTT: legacy nested else+if compiles to doubly-braced else { if }", "[codegen-entt][control-flow]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "trait Health:\n"
        "    var hp: int = 0\n"
        "rule HealthState:\n"
        "    each:\n"
        "        Health\n"
        "    on tick:\n"
        "        if hp > 50:\n"
        "            hp = 1\n"
        "        else:\n"
        "            if hp > 0:\n"
        "                hp = 2\n"
        "            else:\n"
        "                hp = 3\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("if (health_comp.hp > 50) {"));
            CHECK(code.contains("health_comp.hp = 1;"));
            CHECK(code.contains("if (health_comp.hp > 0) {"));
            CHECK(code.contains("health_comp.hp = 2;"));
            CHECK(code.contains("health_comp.hp = 3;"));

            // The doubly-braced shape: an outer `} else {` immediately
            // followed (module whitespace/indentation) by the nested `if`,
            // itself followed by its own `} else {` for the innermost body —
            // two separate else-blocks, not one flat else-if cascade.
            const auto outer_close_else = code.find("} else {\n");
            REQUIRE(outer_close_else != std::string::npos);
            const auto inner_if = code.find("if (health_comp.hp > 0) {", outer_close_else);
            REQUIRE(inner_if != std::string::npos);
            const auto inner_close_else = code.find("} else {\n", inner_if);
            REQUIRE(inner_close_else != std::string::npos);
        }
    }
}

// Same condition/body pairing and order as the baseline above ("if hp > 50 /
// else nested-if hp > 0 / else"), but spelled with the new `else if` grammar.
// Compiled behavior must be equivalent: same branch selected for every
// combination of hp values. Before section 5.2 extends the IfStmt lowering to
// walk else_if_branches, the emitter silently drops the middle branch — this
// is expected to fail until that lowering lands.
TEST_CASE("Codegen EnTT: else-if chain compiles equivalent to legacy nested else+if", "[codegen-entt][control-flow]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "trait Health:\n"
        "    var hp: int = 0\n"
        "rule HealthState:\n"
        "    each:\n"
        "        Health\n"
        "    on tick:\n"
        "        if hp > 50:\n"
        "            hp = 1\n"
        "        else if hp > 0:\n"
        "            hp = 2\n"
        "        else:\n"
        "            hp = 3\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("if (health_comp.hp > 50) {"));
            CHECK(code.contains("health_comp.hp = 1;"));
            CHECK(code.contains("else if (health_comp.hp > 0) {"));
            CHECK(code.contains("health_comp.hp = 2;"));
            CHECK(code.contains("health_comp.hp = 3;"));

            // Flat cascade, not the doubly-braced legacy shape: exactly one
            // `else if` in the shared handler-body lambda (dedupe-handler-
            // dispatch-codegen: emitted once and invoked from both the
            // targeted-recipient and broadcast dispatch sites). 2 would
            // indicate the doubly-braced `else { if` shape leaking back in.
            CHECK(count_occurrences(code, "else if (") == 1);
            CHECK(code.contains("} else {\n"));
        }
    }
}

TEST_CASE("Codegen EnTT: nested control flow mutates visible lexical locals without redeclaration",
          "[codegen-entt][lexical-locals]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "event Collision:\n"
        "    other: entity_id\n"
        "trait Values:\n"
        "    var items: list[int]\n"
        "trait Boss:\n"
        "    var rank: int\n"
        "rule Accumulate:\n"
        "    each:\n"
        "        Values\n"
        "    on Collision as c:\n"
        "        var sum = 0\n"
        "        var maximum = 0\n"
        "        var count = 0\n"
        "        var cursor = 1\n"
        "        for value in items:\n"
        "            sum += value\n"
        "            count += 1\n"
        "            if value > maximum:\n"
        "                maximum = value\n"
        "                cursor = cursor + 1\n"
        "            else:\n"
        "                cursor += 2\n"
        "        match c.other:\n"
        "            Boss as boss =>\n"
        "                sum += boss.rank\n"
        "                count += 1\n"
        "            _ =>\n"
        "                cursor += 4\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(!code.contains("auto sum +="));
    CHECK(!code.contains("auto count +="));
    CHECK(!code.contains("auto maximum = value"));
    CHECK(!code.contains("auto cursor = (cursor + 1)"));
    CHECK(code.contains("sum = cactus::num::add(sum, value);"));
    CHECK(code.contains("count = cactus::num::add(count, 1);"));
    CHECK(code.contains("maximum = value;"));
    CHECK(code.contains("cursor = cactus::num::add(cursor, 1);"));
    CHECK(code.contains("sum = cactus::num::add(sum, boss->rank);"));
}

TEST_CASE("Codegen EnTT: a let local shadows a trait field of the same name", "[codegen-entt][lexical-locals]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event Ping\n"
        "trait Motion:\n"
        "    var pose: int = 0\n"
        "    var speed: int = 0\n"
        "rule Animate:\n"
        "    each: Motion as motion\n"
        "    on Ping:\n"
        "        let pose = motion.speed + 1\n"
        "        if pose == motion.pose:\n"
        "            return\n"
        "        motion.pose = pose\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("if (pose == motion.pose)"));
    CHECK(code.contains("motion.pose = pose;"));
    CHECK_FALSE(code.contains("_comp.pose == motion.pose"));
}

TEST_CASE("Codegen EnTT: unsupported generic extern scaffold is rejected", "[codegen-entt][extern-rule]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "trait Position:\n"
        "    var x: float\n"
        "trait Velocity:\n"
        "    var dx: float\n"
        "event run\n"
        "extern rule ParticleSystem:\n"
        "    each:\n"
        "        Position\n"
        "        Velocity\n"
        "    on run:\n"
        "        writes:\n"
        "            Position\n"
        "            Velocity\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<ExternRuleNode>(&decl)) {
            CHECK_THROWS_AS(EnttSystemEmitter::emit_extern_system(*sys, decorated), std::runtime_error);
        }
    }
}

TEST_CASE("Codegen EnTT: unsupported ordered extern scaffold is rejected", "[codegen-entt][extern-rule]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "trait Position:\n"
        "    var y: float\n"
        "event run\n"
        "extern rule SortedRenderer:\n"
        "    each:\n"
        "        Position\n"
        "    order by:\n"
        "        Position.y desc\n"
        "    on run:\n"
        "        reads:\n"
        "            Position\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<ExternRuleNode>(&decl)) {
            CHECK_THROWS_AS(EnttSystemEmitter::emit_extern_system(*sys, decorated), std::runtime_error);
        }
    }
}

TEST_CASE("Codegen EnTT: rule order by emits registry sort for single key", "[codegen-entt][rule-order-by]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "trait Sprite:\n"
        "    var layer: int\n"
        "rule Render:\n"
        "    each:\n"
        "        Sprite as s\n"
        "    order by:\n"
        "        s.layer asc\n"
        "    on tick:\n"
        "        let x = 1\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            // The comparator sorts a snapshot of the actually-filtered
            // entities (safe to call registry.get<> on for every filter
            // trait), then the anchor pool is permuted to match via EnTT's
            // range-sort overload rather than a comparator invoked over the
            // anchor's whole (potentially wider) pool.
            CHECK(code.contains("std::ranges::stable_sort("));
            CHECK(code.contains("registry.storage<::cactus_gen::Sprite>().sort_as("));
            // A single-storage view always iterates the sorted pool and has no use<>.
            CHECK(!code.contains("view.use<"));
            // Each key is evaluated by a per-entity extractor lambda rather
            // than being inlined twice into the comparator, so an arbitrary
            // expression lowers through the ordinary expression emitter.
            CHECK(code.contains("= [&](entt::entity entity) {"));
            CHECK(code.contains("return s.layer;"));
            CHECK(code.contains("cactus::num::key_order("));
            CHECK(code.contains("cactus_keys_0[cactus_rhs], false);"));
            // Equal keys fall back to creation order, not the snapshot's pool order,
            // read once per row rather than once per comparison.
            CHECK(code.contains("registry.storage<cactus::runtime::entt_backend::CreationOrdinal>();"));
            CHECK(code.contains("cactus_ties.push_back(cactus_ordinals.get(cactus_row).value);"));
            CHECK(code.contains("return cactus_ties[cactus_lhs] < cactus_ties[cactus_rhs];"));
            CHECK_FALSE(code.contains("[cactus_lhs]).value < registry.get<"));
        }
    }
}

TEST_CASE("Codegen EnTT: rule order by emits multi-key comparator", "[codegen-entt][rule-order-by]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "trait Position:\n"
        "    var pos: vec2\n"
        "trait Sprite:\n"
        "    var layer: int\n"
        "rule Render:\n"
        "    each:\n"
        "        Position as p\n"
        "        Sprite as s\n"
        "    order by:\n"
        "        s.layer asc\n"
        "        p.pos.y desc\n"
        "    on tick:\n"
        "        let x = 1\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            // Lexicographic: the primary key compares ascending and only a tie
            // falls through to the secondary key's descending compare.
            CHECK(code.contains("return s.layer;"));
            CHECK(code.contains("return p.pos.y;"));
            CHECK(code.contains("view.use<"));
            const auto ascending  = code.find("cactus_keys_0[cactus_rhs], false);");
            const auto descending = code.find("cactus_keys_1[cactus_rhs], true);");
            CHECK(ascending != std::string::npos);
            CHECK(descending != std::string::npos);
            CHECK(ascending < descending);
        }
    }
}

TEST_CASE("Codegen EnTT: rule without order by emits no sort call", "[codegen-entt][rule-order-by]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "trait Sprite:\n"
        "    var layer: int\n"
        "rule Render:\n"
        "    each:\n"
        "        Sprite\n"
        "    on tick:\n"
        "        let x = 1\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(!code.contains("registry.sort<"));
        }
    }
}

TEST_CASE("Codegen EnTT: generic extern rule name does not infer lifecycle dispatch", "[codegen-entt][extern-rule]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "trait Position:\n"
        "    var x: float\n"
        "event run\n"
        "extern rule SpriteRenderer:\n"
        "    each:\n"
        "        Position\n"
        "    on run:\n"
        "        reads:\n"
        "            Position\n",
        program);

    CHECK_THROWS_AS(CppEnttCodegen::generate(decorated), std::runtime_error);
}

TEST_CASE("Codegen EnTT: stdlib-style spelling cannot impersonate compiler-owned extern",
          "[codegen-entt][extern-rule]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "trait Transform:\n"
        "    var position: vec2\n"
        "trait Renderer:\n"
        "    var layer: int\n"
        "event run\n"
        "extern rule SpriteRenderer:\n"
        "    each:\n"
        "        Transform\n"
        "        Renderer\n"
        "    on run:\n"
        "        reads:\n"
        "            Transform\n"
        "            Renderer\n",
        program);

    CHECK_THROWS_AS(CppEnttCodegen::generate(decorated), std::runtime_error);
}

TEST_CASE("Codegen EnTT: self lowers to current entity and destroy self uses recursive helper",
          "[codegen-entt][hierarchy]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "trait Parent:\n"
        "    var parent: entity_id\n"
        "trait Link:\n"
        "    var target: entity_id\n"
        "rule Hierarchy:\n"
        "    each:\n"
        "        Link as link\n"
        "    on tick:\n"
        "        add Parent to link.target:\n"
        "            parent = self\n"
        "        destroy self\n",
        program);

    auto code             = CppEnttCodegen::generate(decorated);
    const auto value_name = extract_temp_name(code, "cactus_gen_value_");
    REQUIRE_FALSE(value_name.empty());
    CHECK(code.contains(value_name + ".parent = entity"));
    CHECK(code.contains("cactus_destroy_entity_recursive(registry, entity)"));
}

TEST_CASE("Codegen EnTT: flat transform propagation extern rule is recognized", "[codegen-entt][hierarchy]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.transform.flat\n"
        "trait Parent:\n"
        "    var parent: entity_id\n"
        "trait LocalTransform:\n"
        "    var position: vec2\n"
        "    var rotation: float\n"
        "    var scale: vec2\n"
        "trait WorldTransform:\n"
        "    var position: vec2\n"
        "    var rotation: float\n"
        "    var scale: vec2\n"
        "event run\n"
        "extern rule TransformPropagation:\n"
        "    each:\n"
        "        Parent\n"
        "        LocalTransform\n"
        "        WorldTransform\n"
        "    on run:\n"
        "        reads:\n"
        "            Parent\n"
        "            LocalTransform\n"
        "        writes:\n"
        "            WorldTransform\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::entt_backend::propagate_hierarchy<::cactus_gen::WorldTransform>("));
    CHECK(code.contains("parent_world.position.x + local.position.x"));
    CHECK(code.contains("cactus::runtime::entt_backend::hierarchy_index<::cactus_gen::Parent>(registry), PROPAGATION"));
}

TEST_CASE("Codegen EnTT: hierarchy propagation callbacks test world and local presence", "[codegen-entt][hierarchy]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.transform.flat\n"
        "trait Parent:\n"
        "    var parent: entity_id\n"
        "trait LocalTransform:\n"
        "    var position: vec2\n"
        "    var rotation: float\n"
        "    var scale: vec2\n"
        "trait WorldTransform:\n"
        "    var position: vec2\n"
        "    var rotation: float\n"
        "    var scale: vec2\n"
        "event run\n"
        "extern rule TransformPropagation:\n"
        "    each:\n"
        "        Parent\n"
        "        LocalTransform\n"
        "        WorldTransform\n"
        "    on run:\n"
        "        reads:\n"
        "            Parent\n"
        "            LocalTransform\n"
        "        writes:\n"
        "            WorldTransform\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::entt_backend::propagate_hierarchy<::cactus_gen::WorldTransform>("));
    CHECK_FALSE(code.contains(".get_parent"));
    CHECK(code.contains("registry.all_of<::cactus_gen::LocalTransform, ::cactus_gen::WorldTransform>(entity)"));
    CHECK(code.contains(
        ".has_world = [&](entt::entity entity) { return registry.all_of<::cactus_gen::WorldTransform>(entity); }"));
}

TEST_CASE("Codegen EnTT: volume transform propagation extern rule is recognized", "[codegen-entt][hierarchy]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.transform.volume\n"
        "trait Parent:\n"
        "    var parent: entity_id\n"
        "trait LocalTransform:\n"
        "    var position: vec3\n"
        "    var rotation: quat\n"
        "    var scale: vec3\n"
        "trait WorldTransform:\n"
        "    var position: vec3\n"
        "    var rotation: quat\n"
        "    var scale: vec3\n"
        "event run\n"
        "extern rule TransformPropagation:\n"
        "    each:\n"
        "        Parent\n"
        "        LocalTransform\n"
        "        WorldTransform\n"
        "    on run:\n"
        "        reads:\n"
        "            Parent\n"
        "            LocalTransform\n"
        "        writes:\n"
        "            WorldTransform\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("world.position = Vector3{"));
    CHECK(code.contains("parent_world.position.x + local.position.x"));
    CHECK(code.contains("cactus::runtime::stdlib::math::quat::compose(parent_world.rotation, local.rotation)"));
    CHECK(code.contains("parent_world.scale.z * local.scale.z"));
}

TEST_CASE("Codegen EnTT: stdlib flat colliders emit query helpers and no collision pass",
          "[codegen-entt][stdlib][physics]") {
    ProgramNode ast;
    DecoratedProgram program;
    program.ast = &ast;

    ResolvedTrait world;
    world.name = "WorldTransform";
    world.fields.push_back({.name = "position", .type = {.kind = TypeKind::Vec2, .name = "vec2"}, .is_var = true});
    world.fields.push_back({.name = "rotation", .type = {.kind = TypeKind::Float, .name = "float"}, .is_var = true});
    world.fields.push_back({.name = "scale", .type = {.kind = TypeKind::Vec2, .name = "vec2"}, .is_var = true});
    program.traits[world.name] = world;

    ResolvedTrait collider;
    collider.name      = "Collider";
    collider.is_pub    = true;
    collider.is_stdlib = true;
    collider.fields.push_back({.name = "layer", .type = {.kind = TypeKind::Int, .name = "int"}, .is_var = true});
    collider.fields.push_back({.name = "mask", .type = {.kind = TypeKind::Int, .name = "int"}, .is_var = true});
    program.traits[collider.name] = collider;

    ResolvedTrait box;
    box.name      = "BoxCollider";
    box.is_pub    = true;
    box.is_stdlib = true;
    box.fields.push_back({.name = "size", .type = {.kind = TypeKind::Vec2, .name = "vec2"}, .is_var = true});
    program.traits[box.name] = box;

    ResolvedTrait circle;
    circle.name      = "CircleCollider";
    circle.is_pub    = true;
    circle.is_stdlib = true;
    circle.fields.push_back({.name = "radius", .type = {.kind = TypeKind::Float, .name = "float"}, .is_var = true});
    program.traits[circle.name] = circle;

    ResolvedTrait capsule;
    capsule.name      = "CapsuleCollider";
    capsule.is_pub    = true;
    capsule.is_stdlib = true;
    capsule.fields.push_back({.name = "radius", .type = {.kind = TypeKind::Float, .name = "float"}, .is_var = true});
    capsule.fields.push_back({.name = "height", .type = {.kind = TypeKind::Float, .name = "float"}, .is_var = true});
    program.traits[capsule.name] = capsule;

    const auto code = CppEnttCodegen::generate(program);
    CHECK(code.contains(
        "registry.view<::cactus_gen::WorldTransform, ::cactus_gen::Collider, ::cactus_gen::BoxCollider>()"));
    CHECK(!code.contains("cactus_dispatch_stdlib_flat_collisions"));
    CHECK(!code.contains("CollisionEnterEvent"));
}

TEST_CASE("Codegen EnTT: stdlib flat collider queries emit cast and overlap helpers",
          "[codegen-entt][stdlib][physics]") {
    ProgramNode ast;
    DecoratedProgram program;
    program.ast = &ast;

    ResolvedEnum kind;
    kind.name                = "QueryResultKind";
    kind.variants            = {"Empty", "Hit"};
    program.enums[kind.name] = kind;

    ResolvedStruct contact;
    contact.name                  = "QueryContact2D";
    contact.fields                = {{.name = "other", .type = make_entity_id_type()},
                                     {.name = "normal", .type = make_vec2_type()},
                                     {.name = "distance", .type = make_float_type()},
                                     {.name = "overlap", .type = make_vec2_type()}};
    program.structs[contact.name] = contact;

    ResolvedStruct query_result;
    query_result.name   = "QueryResult2D";
    query_result.fields = {{.name = "kind", .type = {.kind = TypeKind::Enum, .name = "QueryResultKind"}},
                           {.name = "contact", .type = {.kind = TypeKind::Struct, .name = "QueryContact2D"}}};
    program.structs[query_result.name] = query_result;

    ResolvedTrait world;
    world.name = "WorldTransform";
    world.fields.push_back({.name = "position", .type = {.kind = TypeKind::Vec2, .name = "vec2"}, .is_var = true});
    world.fields.push_back({.name = "rotation", .type = {.kind = TypeKind::Float, .name = "float"}, .is_var = true});
    world.fields.push_back({.name = "scale", .type = {.kind = TypeKind::Vec2, .name = "vec2"}, .is_var = true});
    program.traits[world.name] = world;

    ResolvedTrait collider;
    collider.name      = "Collider";
    collider.is_pub    = true;
    collider.is_stdlib = true;
    collider.fields.push_back({.name = "layer", .type = {.kind = TypeKind::Int, .name = "int"}, .is_var = true});
    collider.fields.push_back({.name = "mask", .type = {.kind = TypeKind::Int, .name = "int"}, .is_var = true});
    program.traits[collider.name] = collider;

    ResolvedTrait box;
    box.name      = "BoxCollider";
    box.is_pub    = true;
    box.is_stdlib = true;
    box.fields.push_back({.name = "size", .type = {.kind = TypeKind::Vec2, .name = "vec2"}, .is_var = true});
    program.traits[box.name] = box;

    ResolvedTrait circle;
    circle.name      = "CircleCollider";
    circle.is_pub    = true;
    circle.is_stdlib = true;
    circle.fields.push_back({.name = "radius", .type = {.kind = TypeKind::Float, .name = "float"}, .is_var = true});
    program.traits[circle.name] = circle;

    ResolvedTrait capsule;
    capsule.name      = "CapsuleCollider";
    capsule.is_pub    = true;
    capsule.is_stdlib = true;
    capsule.fields.push_back({.name = "radius", .type = {.kind = TypeKind::Float, .name = "float"}, .is_var = true});
    capsule.fields.push_back({.name = "height", .type = {.kind = TypeKind::Float, .name = "float"}, .is_var = true});
    program.traits[capsule.name] = capsule;

    const auto code = CppEnttCodegen::generate(program);
    CHECK(code.contains("QueryResult2D cactus_query_cast_nearest(entt::registry& registry"));
    CHECK(code.contains("if (delta.x == 0.0F && delta.y == 0.0F)"));
    CHECK(code.contains("if (!cactus_find_flat_collider(registry, subject_entity, subject))"));
    CHECK(code.contains("return cactus_empty_query_result();"));
    CHECK(code.contains("cactus_flat_beats(registry, *contact, -contact->distance, nearest"));
    CHECK(code.contains("entry > exit || entry < 0.0F || entry > 1.0F"));
    CHECK(code.contains("const float distance = cactus_flat_length(delta) * std::max(0.0F, entry)"));
    CHECK(code.contains("normal.y = delta.y > 0.0F ? -1.0F : 1.0F"));
    CHECK(code.contains("QueryResult2D cactus_query_overlap_deepest(entt::registry& registry"));
    CHECK(code.contains("const float amount = std::abs(contact->overlap.x) + std::abs(contact->overlap.y)"));
    CHECK(code.contains("cactus_flat_beats(registry, *contact, amount, deepest, deepest_amount)"));
    CHECK(code.contains("std::ranges::sort(contacts, {}, [&](const ::cactus_gen::QueryContact2D& contact)"));
    CHECK(code.contains("std::vector<::cactus_gen::QueryContact2D> cactus_query_overlap_all(entt::registry& registry"));
    CHECK(code.contains("candidate.entity == exclude || !cactus_query_mask_allows(candidate, mask)"));
    CHECK(code.contains("contacts.push_back(*contact)"));
    CHECK(code.contains("return contacts;"));
}

TEST_CASE("Codegen EnTT: bounded foreach evaluates iterable once", "[codegen-entt][foreach]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub event tick:\n"
        "    dt: float\n"
        "struct Hit:\n"
        "    victim: entity_id\n"
        "event Damage:\n"
        "    amount: int\n"
        "trait Detector:\n"
        "    var hits: list[Hit]\n"
        "rule Detect:\n"
        "    each:\n"
        "        Detector\n"
        "    on tick:\n"
        "        for hit in hits:\n"
        "            emit Damage to hit.victim:\n"
        "                amount = 1\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("auto foreach_snapshot_"));
    CHECK(code.contains("= detector_comp.hits;"));
    CHECK(code.contains("for ([[maybe_unused]] const auto& hit : foreach_snapshot_"));
    CHECK(code.contains("if (registry.valid(hit.victim))"));
}

TEST_CASE("Codegen EnTT: projected traits use registry components in filters",
          "[codegen-entt][project]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub event tick:\n"
        "    dt: float\n"
        "trait Health:\n"
        "    var hp: int\n"
        "trait DamageFlash:\n"
        "    var intensity: float = 0.0\n"
        "rule Producer:\n"
        "    each:\n"
        "        Health\n"
        "    on tick:\n"
        "        project DamageFlash:\n"
        "            intensity = 1.0\n"
        "rule Consumer:\n"
        "    each:\n"
        "        Health\n"
        "        DamageFlash as flash\n"
        "    without:\n"
        "        Suppressed\n"
        "    after:\n"
        "        Producer\n"
        "    on tick:\n"
        "        hp = hp - 1\n"
        "trait Suppressed\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    const auto projected_name = extract_temp_name(code, "cactus_gen_projected_");
    REQUIRE_FALSE(projected_name.empty());
    CHECK(code.contains("auto& " + projected_name +
                        " = ::cactus::runtime::entt_backend::project_trait<::cactus_gen::DamageFlash>(registry, entity)"));
    CHECK(code.contains(projected_name + ".intensity = 1.0F"));
    CHECK(code.contains(
        "registry.view<::cactus_gen::Health, ::cactus_gen::DamageFlash>(entt::exclude<::cactus_gen::Suppressed>)"));
    CHECK(code.contains("auto& flash = damage_flash_comp"));
    CHECK(!code.contains("cactus_projected_DamageFlash"));
    CHECK(!code.contains("cactus_try_get_projected_or_durable_DamageFlash"));
    CHECK(!code.contains("cactus_has_projected_or_durable_Suppressed"));
}

TEST_CASE("Codegen EnTT: filtered rules use native views and no early-return guards", "[codegen-entt][project]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub event tick:\n"
        "    dt: float\n"
        "trait Wanted\n"
        "trait Blocked\n"
        "rule Consumer:\n"
        "    each:\n"
        "        Wanted\n"
        "    without:\n"
        "        Blocked\n"
        "    on tick:\n"
        "        let seen = 1\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("registry.view<::cactus_gen::Wanted>(entt::exclude<::cactus_gen::Blocked>)"));
            CHECK(!code.contains("registry.storage<entt::entity>()"));
            CHECK(!code.contains("return;"));
        }
    }
}

TEST_CASE("Codegen EnTT: a projected marker trait is projected without a value", "[codegen-entt][project]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub event tick:\n"
        "    dt: float\n"
        "trait Actor\n"
        "trait Grounded\n"
        "rule Producer:\n"
        "    each:\n"
        "        Actor\n"
        "    on tick:\n"
        "        project Grounded\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("::cactus::runtime::entt_backend::project_trait<::cactus_gen::Grounded>(registry, entity);"));
    CHECK(!code.contains("registry.try_get<Grounded>"));
    CHECK(!code.contains("std::optional<Grounded>"));
}

// ── std.text.format codegen tests (add-stdlib-text-format) ───────────────────

TEST_CASE("Codegen EnTT: aliased std.text.format lowers to std::format in rule handler",
          "[codegen-entt][std-text-format]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.text as text\n"
        "event tick:\n"
        "    dt: float\n"
        "trait Score:\n"
        "    var value: int\n"
        "rule Display:\n"
        "    each:\n"
        "        Score\n"
        "    on tick:\n"
        "        let s = text.format(\"Score: {}\", value)\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("std::format("));
    CHECK(code.contains("\"Score: {}\""));
}

TEST_CASE("Codegen EnTT: std.text import causes format header to be emitted", "[codegen-entt][std-text-format]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.text as text\n"
        "event tick:\n"
        "    dt: float\n"
        "trait Score:\n"
        "    var value: int\n"
        "rule Display:\n"
        "    each:\n"
        "        Score\n"
        "    on tick:\n"
        "        let s = text.format(\"Score: {}\", value)\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("#include <format>"));
}

TEST_CASE("Codegen EnTT: no std.text import means no format header", "[codegen-entt][std-text-format]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "trait Score:\n"
        "    var value: int\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(!code.contains("#include <format>"));
}

TEST_CASE("Codegen EnTT: unaliased std.text format lowers to std::format in rule handler",
          "[codegen-entt][std-text-format]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.text\n"
        "event tick:\n"
        "    dt: float\n"
        "trait Score:\n"
        "    var value: int\n"
        "rule Display:\n"
        "    each:\n"
        "        Score\n"
        "    on tick:\n"
        "        let s = format(\"Score: {}\", value)\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("std::format("));
}

// ── Task 3.5: Template-backed entity backend tests ────────────────────────────

TEST_CASE("Codegen EnTT: template-backed entity emits template components plus overrides", "[codegen-entt][entity]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "trait Shape:\n"
        "    var size: float = 16.0\n"
        "trait Collectible:\n"
        "    var point_value: int = 10\n"
        "trait WorldTransform:\n"
        "    var x: float = 0.0\n"
        "template BlueGem:\n"
        "    Shape:\n"
        "        size = 16.0\n"
        "    Collectible:\n"
        "        point_value = 10\n"
        "    WorldTransform\n"
        "entity Gem1 from BlueGem:\n"
        "    WorldTransform:\n"
        "        x = 250.0\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    // Should have a create function for Gem1 that emplaces Shape, Collectible, and WorldTransform
    CHECK(code.contains("create_gem1"));
    CHECK(code.contains("emplace<::cactus_gen::Shape>"));
    CHECK(code.contains("emplace<::cactus_gen::Collectible>"));
    CHECK(code.contains("emplace<::cactus_gen::WorldTransform>"));
}

TEST_CASE("Codegen EnTT: flat archetype's non-hinted creation function delegates to its hinted counterpart",
          "[codegen-entt][entity]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "trait Position:\n"
        "    var x: float\n"
        "template Particle:\n"
        "    Position:\n"
        "        x = 1.0\n",
        program);

    const auto code    = CppEnttCodegen::generate(decorated);
    const auto wrapper = generated_function(code, "entt::entity create_particle(entt::registry& registry)");
    CHECK(wrapper ==
          "entt::entity create_particle(entt::registry& registry) {\n"
          "    return create_particle_at(registry, cactus::runtime::entt_backend::create_entity(registry));\n"
          "}\n");
    // Not a second copy of create_particle_at's field-initialization statements.
    CHECK(!wrapper.contains("component"));
    CHECK(!wrapper.contains("registry.emplace<Position>"));
}

TEST_CASE("Codegen EnTT: mixed entity creation order preserved", "[codegen-entt][entity]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "trait Tag:\n"
        "    var v: int = 0\n"
        "template T:\n"
        "    Tag:\n"
        "        v = 1\n"
        "entity A:\n"
        "    Tag\n"
        "entity B from T:\n"
        "    Tag:\n"
        "        v = 2\n"
        "entity C:\n"
        "    Tag\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);
    // A, B, C should be filled in that order in the init function
    const auto pos_a =
        code.find("::cactus_gen::detail::test::create_a_at(registry, ::cactus_gen::detail::generated_named_slots().test.A)");
    const auto pos_b =
        code.find("::cactus_gen::detail::test::create_b_at(registry, ::cactus_gen::detail::generated_named_slots().test.B)");
    const auto pos_c =
        code.find("::cactus_gen::detail::test::create_c_at(registry, ::cactus_gen::detail::generated_named_slots().test.C)");
    REQUIRE(pos_a != std::string::npos);
    REQUIRE(pos_b != std::string::npos);
    REQUIRE(pos_c != std::string::npos);
    CHECK(pos_a < pos_b);
    CHECK(pos_b < pos_c);
}
// ── std.editor codegen tests (add-std-editor) ──────────────────────────────

TEST_CASE("Codegen EnTT: editor.cactus module generates EditorState component, Editor entity, extern rule stubs",
          "[codegen-entt][stdlib][editor]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.editor\n"
        "pub event tick:\n"
        "    dt: float\n"
        "pub enum GizmoMode:\n"
        "    Select\n"
        "    Translate\n"
        "    Rotate\n"
        "    Scale\n"
        "    Place\n"
        "pub trait EditorState:\n"
        "    var active: bool = true\n"
        "    var mode: GizmoMode = GizmoMode.Select\n"
        "    var selected: entity_id\n"
        "    var active_template: string = \"\"\n"
        "    var focused_trait: string = \"\"\n"
        "    var focused_field: string = \"\"\n"
        "pub entity Editor:\n"
        "    EditorState\n"
        "pub trait EditorSelected\n"
        "pub trait EditorSnap:\n"
        "    var position_snap: float = 0.0\n"
        "    var rotation_snap: float = 0.0\n"
        "    var scale_snap: float = 0.0\n"
        "pub event EditorSelectionChanged:\n"
        "    previous: entity_id\n"
        "    current: entity_id\n"
        "pub extern func hit_test_2d(screen_pos: vec2, mask: int) entity_id\n"
        // EditorPropertyPanel, not EditorTemplatePalette: GizmoRenderer2D/3D and
        // EditorTemplatePalette stopped being compiler-owned extern rules
        // (editor-declarative-rendering) — EditorPropertyPanel is the sole
        // remaining one, still exercising the same generic
        // extern-rule-stub-emission mechanism this test checks.
        "pub extern rule EditorPropertyPanel:\n"
        "    each:\n"
        "        EditorState\n"
        "    on tick:\n"
        "        reads:\n"
        "            EditorState\n"
        "        effects:\n"
        "            editor\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);

    // EditorState should have a component struct
    CHECK(code.contains("struct EditorState"));
    // Editor entity should be created
    CHECK(code.contains("create_editor"));
    // EditorSelected marker trait should be registered
    CHECK(code.contains("struct EditorSelected"));
    // EditorSnap should have fields
    CHECK(code.contains("struct EditorSnap"));
    // EditorSelectionChanged event should have a struct
    CHECK(code.contains("struct EditorSelectionChanged"));
    // EditorPropertyPanel extern rule stub (snake_case name)
    CHECK(code.contains("editor_property_panel_tick"));
    // HexColor for #00FF00FF is not in this test, but HexColor conversion path should exist
}

// EditorActiveModeImpl (runtime.hpp) is a fixed std::function<int(entt::registry&)> —
// program-independent, so it can't name a per-program generated enum type (same reasoning as
// the active_mode()/mode_label() call-site bridging below). The registered impl lambda's body
// must cast EditorState.mode (GizmoMode-typed) back to int to match that fixed signature.
TEST_CASE("Codegen EnTT: editor active_mode() reads the singleton EditorState.mode via a registered impl",
          "[codegen-entt][stdlib][editor][enum]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.editor\n"
        "use std.editor\n"
        "pub event tick\n"
        "pub enum GizmoMode:\n"
        "    Select\n"
        "    Translate\n"
        "pub trait EditorState:\n"
        "    var active: bool = true\n"
        "    var mode: GizmoMode = GizmoMode.Select\n"
        "pub entity Editor:\n"
        "    EditorState\n"
        "pub extern func active_mode() GizmoMode\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    // Impl registered from generated_init_project, reading EditorState.mode off the
    // singleton Editor entity — mirrors the hit_test/spawn/raycast impl-registration idiom.
    const auto init = generated_function(code, "void generated_init_project");
    CHECK(init.contains("register_editor_active_mode_impl("));
    CHECK(init.contains("reg.view<::cactus_gen::EditorState>()"));
    CHECK(init.contains("-> int {"));
    CHECK(init.contains("static_cast<int>(view.get<::cactus_gen::EditorState>(entity).mode)"));
}

TEST_CASE("Codegen EnTT: editor template_names()/template_index() expose a declaration-ordered companion list",
          "[codegen-entt][stdlib][editor][editor-template-registry]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.editor\n"
        "use std.editor\n"
        "pub event tick\n"
        "pub trait EditorState:\n"
        "    var active: bool = true\n"
        "pub entity Editor:\n"
        "    EditorState\n"
        "trait Position:\n"
        "    var value: vec2 = vec2(0.0, 0.0)\n"
        "pub template Box:\n"
        "    Position\n"
        "pub template PlayerSpawn:\n"
        "    Position\n"
        "pub extern func template_names() list[string]\n"
        "pub extern func template_index(name: string) int\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto order_start = code.find("cactus_template_registry = {{");
    REQUIRE(order_start != std::string::npos);
    const auto box_pos   = code.find("\"Box\"", order_start);
    const auto spawn_pos = code.find("\"PlayerSpawn\"", order_start);
    REQUIRE(box_pos != std::string::npos);
    REQUIRE(spawn_pos != std::string::npos);
    CHECK(box_pos < spawn_pos);
    CHECK(code.contains("inline constexpr std::array<TemplateEntry, 2> cactus_template_registry = {{"));
    CHECK(code.contains("std::vector<std::string> editor_template_names() {"));
    CHECK(code.contains("int editor_template_index(const std::string& name) noexcept {"));
    CHECK(code.contains("return -1;"));
}

// The palette stores every factory as entt::entity(*)(entt::registry&), which a
// parameterized template's create_<name> cannot convert to; failing here beats
// emitting a translation unit that does not compile.
TEST_CASE("Codegen EnTT: editor palette rejects a pub template that takes parameters",
          "[codegen-entt][stdlib][editor][template-parameters]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.editor\n"
        "use std.editor\n"
        "pub event tick\n"
        "pub trait EditorState:\n"
        "    var active: bool = true\n"
        "pub entity Editor:\n"
        "    EditorState\n"
        "trait Position:\n"
        "    var value: vec2 = vec2(0.0, 0.0)\n"
        "pub template Box(origin: vec2):\n"
        "    Position:\n"
        "        value = origin\n"
        "pub extern func template_names() list[string]\n",
        program);

    CHECK_THROWS_AS(CppEnttCodegen::generate(decorated), std::runtime_error);
}

// A parameterless pub template stays registrable, so the check above must not
// fire on a template whose slots all carry bound values.
TEST_CASE("Codegen EnTT: editor palette still accepts parameterless pub templates",
          "[codegen-entt][stdlib][editor][template-parameters]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.editor\n"
        "use std.editor\n"
        "pub event tick\n"
        "pub trait EditorState:\n"
        "    var active: bool = true\n"
        "pub entity Editor:\n"
        "    EditorState\n"
        "trait Position:\n"
        "    var value: vec2 = vec2(0.0, 0.0)\n"
        "pub template Box:\n"
        "    Position\n"
        "pub extern func template_names() list[string]\n",
        program);

    CHECK_NOTHROW(CppEnttCodegen::generate(decorated));
}

TEST_CASE(
    "Codegen EnTT: clean-named editor extern funcs active_mode/template_names/screen_size lower without "
    "registry injection except active_mode",
    "[codegen-entt][editor][stdlib]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub event tick\n"
        "pub enum GizmoMode:\n"
        "    Select\n"
        "    Translate\n"
        "pub extern func active_mode() GizmoMode\n"
        "pub extern func template_names() list[string]\n"
        "pub extern func template_index(name: string) int\n"
        "pub extern func screen_size() vec2\n"
        "trait Probe:\n"
        "    var mode: GizmoMode = GizmoMode.Select\n"
        "    var idx: int = 0\n"
        "    var sz: vec2 = vec2(0.0, 0.0)\n"
        "rule ProbeTest:\n"
        "    each:\n"
        "        Probe\n"
        "    on tick:\n"
        "        mode = active_mode()\n"
        "        idx = template_index(\"Box\")\n"
        "        sz = screen_size()\n",
        program);

    for (const auto* name : {"active_mode", "template_names", "template_index", "screen_size"}) {
        decorated.funcs[name].is_stdlib   = true;
        decorated.funcs[name].module_name = "std.editor";
    }

    const auto code = CppEnttCodegen::generate(decorated);
    const auto rule = generated_function(code, "void probe_test_on");
    CHECK(rule.contains("cactus::runtime::entt_backend::editor_active_mode(registry)"));
    CHECK(rule.contains("cactus::runtime::entt_backend::editor_template_index(\"Box\")"));
    CHECK(rule.contains("cactus::runtime::entt_backend::editor_screen_size()"));
    // Only active_mode reads ECS state (the EditorState singleton); the others read
    // codegen-emitted globals or raw window state and take no registry argument.
    CHECK(!rule.contains("editor_template_index(registry,"));
    CHECK(!rule.contains("editor_screen_size(registry)"));
}

// runtime.hpp's editor_active_mode/editor_mode_label stay int-based (program-independent,
// precompiled — see editor-gizmo-mode-enum's design.md decision 1), so a GizmoMode-typed
// active_mode()/mode_label() call must bridge with a static_cast at the codegen call site
// rather than changing the runtime functions themselves.
TEST_CASE("Codegen EnTT: active_mode() lowers to a static_cast from the runtime's int accessor to GizmoMode",
          "[codegen-entt][editor][stdlib][enum]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub event tick\n"
        "pub enum GizmoMode:\n"
        "    Select\n"
        "    Translate\n"
        "pub extern func active_mode() GizmoMode\n"
        "trait Probe:\n"
        "    var mode: GizmoMode = GizmoMode.Select\n"
        "rule ProbeTest:\n"
        "    each:\n"
        "        Probe\n"
        "    on tick:\n"
        "        mode = active_mode()\n",
        program);

    for (const auto* name : {"active_mode"}) {
        decorated.funcs[name].is_stdlib   = true;
        decorated.funcs[name].module_name = "std.editor";
    }

    const auto code = CppEnttCodegen::generate(decorated);
    const auto rule = generated_function(code, "void probe_test_on");
    CHECK(rule.contains(
        "static_cast<::cactus_gen::GizmoMode>(cactus::runtime::entt_backend::editor_active_mode(registry))"));
}

TEST_CASE("Codegen EnTT: mode_label(mode) lowers to a static_cast from GizmoMode to the runtime's int parameter",
          "[codegen-entt][editor][stdlib][enum]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub event tick\n"
        "pub enum GizmoMode:\n"
        "    Select\n"
        "    Translate\n"
        "pub extern func mode_label(mode: GizmoMode) string\n"
        "trait Probe:\n"
        "    var mode: GizmoMode = GizmoMode.Select\n"
        "    var label: string = \"\"\n"
        "rule ProbeTest:\n"
        "    each:\n"
        "        Probe\n"
        "    on tick:\n"
        "        label = mode_label(mode)\n",
        program);

    for (const auto* name : {"mode_label"}) {
        decorated.funcs[name].is_stdlib   = true;
        decorated.funcs[name].module_name = "std.editor";
    }

    const auto code = CppEnttCodegen::generate(decorated);
    const auto rule = generated_function(code, "void probe_test_on");
    CHECK(rule.contains("cactus::runtime::entt_backend::editor_mode_label(static_cast<int>("));
}

TEST_CASE("Codegen EnTT: EditorGizmoRenderer2D gates on is_editor_active and emits mode-specific debug-draw events",
          "[codegen-entt][stdlib][editor][debug-draw]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.editor\n"
        "use std.editor\n"
        "use std.debug as debug\n"
        "pub event render\n"
        "pub enum GizmoMode:\n"
        "    Select\n"
        "    Translate\n"
        "    Rotate\n"
        "pub trait EditorState:\n"
        "    var active: bool = true\n"
        "    var mode: GizmoMode = GizmoMode.Select\n"
        "pub entity Editor:\n"
        "    EditorState\n"
        "pub trait EditorSelected\n"
        "pub trait EditorGizmo2D:\n"
        "    var mode: GizmoMode = GizmoMode.Translate\n"
        "    var color: color = #00FF00FF\n"
        "    var size: float = 1.0\n"
        "trait WorldTransform:\n"
        "    var position: vec2\n"
        "    var rotation: float\n"
        "    var scale: vec2\n"
        "pub event DrawDebugLine2D:\n"
        "    start: vec2\n"
        "    end: vec2\n"
        "    color: color\n"
        "    thickness: float\n"
        "pub event DrawDebugTriangle2D:\n"
        "    a: vec2\n"
        "    b: vec2\n"
        "    c: vec2\n"
        "    color: color\n"
        "pub event DrawDebugRingOutline2D:\n"
        "    center: vec2\n"
        "    inner_radius: float\n"
        "    outer_radius: float\n"
        "    color: color\n"
        "pub event DrawDebugRectOutline2D:\n"
        "    position: vec2\n"
        "    size: vec2\n"
        "    thickness: float\n"
        "    color: color\n"
        "pub extern func active_mode() GizmoMode\n"
        "pub extern func is_editor_active() bool\n"
        "rule EditorGizmoRenderer2D:\n"
        "    each:\n"
        "        WorldTransform as xform\n"
        "        EditorSelected\n"
        "    on render:\n"
        "        if not is_editor_active():\n"
        "            return\n"
        "        let mode = active_mode()\n"
        "        project EditorGizmo2D:\n"
        "            mode = mode\n"
        "            color = #00FF00FF\n"
        "            size = 1.0\n"
        "        let center = xform.position\n"
        "        emit DrawDebugRectOutline2D:\n"
        "            position = vec2(center.x - 0.5, center.y - 0.5)\n"
        "            size = vec2(1.0, 1.0)\n"
        "            thickness = 0.05\n"
        "            color = #00FF00FF\n"
        "        if mode == GizmoMode.Translate:\n"
        "            emit DrawDebugLine2D:\n"
        "                start = center\n"
        "                end = vec2(center.x + 1.0, center.y)\n"
        "                color = #E62937FF\n"
        "                thickness = 0.05\n"
        "            emit DrawDebugTriangle2D:\n"
        "                a = center\n"
        "                b = center\n"
        "                c = center\n"
        "                color = #E62937FF\n"
        "        if mode == GizmoMode.Rotate:\n"
        "            emit DrawDebugRingOutline2D:\n"
        "                center = center\n"
        "                inner_radius = 0.8\n"
        "                outer_radius = 1.0\n"
        "                color = #66BFFFFF\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto tick = generated_function(code, "void editor_gizmo_renderer2_d_on");
    // Early return when inactive: EditorSelected persists across an editor toggle-off, so the
    // rule can't rely on the filter alone to gate drawing.
    CHECK(tick.contains("editor_is_active(registry)"));
    // Mode drives both the projection and the mode-specific branches, not a hardcoded literal.
    CHECK(tick.contains("editor_active_mode(registry)"));
    CHECK(tick.contains("::cactus::runtime::entt_backend::project_trait<::cactus_gen::EditorGizmo2D>(registry, entity)"));
    CHECK(tick.contains(".mode = mode;"));
    // Always-drawn AABB outline, independent of mode.
    CHECK(tick.contains("DrawDebugRectOutline2DEvent_buffer.push_back("));
    // Translate handles only inside the mode == ::cactus_gen::GizmoMode::Translate branch.
    const auto mode1 = tick.find("if (mode == ::cactus_gen::GizmoMode::Translate) {");
    REQUIRE(mode1 != std::string::npos);
    const auto mode2 = tick.find("if (mode == ::cactus_gen::GizmoMode::Rotate) {");
    REQUIRE(mode2 != std::string::npos);
    CHECK(tick.find("DrawDebugLine2DEvent_buffer.push_back(", mode1) < mode2);
    CHECK(tick.find("DrawDebugRingOutline2DEvent_buffer.push_back(", mode2) != std::string::npos);
}

TEST_CASE(
    "Codegen EnTT: EditorTemplatePalette iterates templates by index, tints via palette_color, and "
    "hit-tests clicks",
    "[codegen-entt][stdlib][editor]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.editor\n"
        "use std.editor\n"
        "pub event render\n"
        "pub enum GizmoMode:\n"
        "    Select\n"
        "    Place\n"
        "pub trait EditorState:\n"
        "    var active: bool = true\n"
        "    var mode: GizmoMode = GizmoMode.Select\n"
        "    var active_template: string = \"\"\n"
        "pub entity Editor:\n"
        "    EditorState\n"
        "pub trait ScreenLabel:\n"
        "    var text: string = \"\"\n"
        "    var position: vec2\n"
        "    var font_size: int = 32\n"
        "    var color: color = #FFFFFFFF\n"
        "    var visible: bool = true\n"
        "pub event DrawScreenRect:\n"
        "    position: vec2\n"
        "    size: vec2\n"
        "    color: color\n"
        "    filled: bool\n"
        "    thickness: float\n"
        "pub extern func template_names() list[string]\n"
        "pub extern func template_index(name: string) int\n"
        "pub extern func palette_label_slot(index: int) entity_id\n"
        "pub extern func palette_color(index: int) color\n"
        "rule EditorTemplatePalette:\n"
        "    each:\n"
        "        EditorState\n"
        "    on render:\n"
        "        let names = template_names()\n"
        "        if not active:\n"
        "            for name in names:\n"
        "                let idx = template_index(name)\n"
        "                let slot = palette_label_slot(idx)\n"
        "                project ScreenLabel to slot:\n"
        "                    text = \"\"\n"
        "                    position = vec2(0.0, 0.0)\n"
        "                    font_size = 14\n"
        "                    color = #FFFFFFFF\n"
        "                    visible = false\n"
        "            return\n"
        "        for name in names:\n"
        "            let idx = template_index(name)\n"
        "            let x = 10.0\n"
        "            let y = 40.0 + (idx * 30.0)\n"
        "            let tint = palette_color(idx)\n"
        "            emit DrawScreenRect:\n"
        "                position = vec2(x, y)\n"
        "                size = vec2(140.0, 26.0)\n"
        "                color = tint\n"
        "                filled = true\n"
        "                thickness = 0.0\n"
        "            let slot = palette_label_slot(idx)\n"
        "            project ScreenLabel to slot:\n"
        "                text = name\n"
        "                position = vec2(x + 6.0, y + 6.0)\n"
        "                font_size = 14\n"
        "                color = #FFFFFFFF\n"
        "                visible = true\n"
        "            if x >= 0.0:\n"
        "                if y >= 0.0:\n"
        "                    active_template = name\n"
        "                    mode = GizmoMode.Place\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto tick = generated_function(code, "void editor_template_palette_on");
    // Inactive branch: labels hidden via ScreenLabel.visible = false, no DrawScreenRect emitted.
    CHECK(tick.contains("visible = false;"));
    // Active branch: index comes from template_index(name), not a loop-local counter — bounded
    // `for` can't mutate an outer-scope var across iterations.
    CHECK(tick.contains("editor_template_index(name)"));
    // Color comes from the palette_color() extern func, not a DSL if-chain — `if`/`for` bodies
    // can't mutate an outer-scope local either (same root cause), so a computed-then-conditionally
    // -overridden local would silently keep its first value.
    CHECK(tick.contains("editor_palette_color(idx)"));
    CHECK(tick.contains("DrawScreenRectEvent_buffer.push_back("));
    // Click hit-testing and the EditorState writes happen directly in this rule (self bound to
    // EditorState), writing the real component fields, not a generic renderer.
    CHECK(tick.contains(".active_template = name;"));
    CHECK(tick.contains(".mode = ::cactus_gen::GizmoMode::Place;"));
}

TEST_CASE("Codegen EnTT: EditorHUDOverlay draws a screen border and mode-text label only while active",
          "[codegen-entt][stdlib][editor]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.editor\n"
        "use std.editor\n"
        "pub event render\n"
        "pub enum GizmoMode:\n"
        "    Select\n"
        "pub trait EditorState:\n"
        "    var active: bool = true\n"
        "    var mode: GizmoMode = GizmoMode.Select\n"
        "pub trait ScreenLabel:\n"
        "    var text: string = \"\"\n"
        "    var position: vec2\n"
        "    var font_size: int = 32\n"
        "    var color: color = #FFFFFFFF\n"
        "    var visible: bool = true\n"
        "pub entity Editor:\n"
        "    EditorState\n"
        "    ScreenLabel:\n"
        "        text = \"\"\n"
        "        position = vec2(10.0, 10.0)\n"
        "        font_size = 14\n"
        "        color = #FFFF00FF\n"
        "        visible = false\n"
        "pub event DrawScreenRect:\n"
        "    position: vec2\n"
        "    size: vec2\n"
        "    color: color\n"
        "    filled: bool\n"
        "    thickness: float\n"
        "pub extern func screen_size() vec2\n"
        "pub extern func mode_label(mode: GizmoMode) string\n"
        "rule EditorHUDOverlay:\n"
        "    each:\n"
        "        EditorState\n"
        "        ScreenLabel\n"
        "    on render:\n"
        "        if not active:\n"
        "            visible = false\n"
        "            return\n"
        "        emit DrawScreenRect:\n"
        "            position = vec2(0.0, 0.0)\n"
        "            size = screen_size()\n"
        "            color = #FFFF00FF\n"
        "            filled = false\n"
        "            thickness = 3.0\n"
        "        let label = mode_label(mode)\n"
        "        text = label\n"
        "        position = vec2(10.0, 10.0)\n"
        "        color = #FFFF00FF\n"
        "        visible = true\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    // snake_case inserts an underscore before every uppercase letter, including consecutive
    // ones in an acronym: "HUD" -> "_h_u_d", not "_hud".
    const auto render = generated_function(code, "void editor_h_u_d_overlay_on");
    // Inactive: hide the label and return, before the border/text-update code runs at all.
    const auto inactive_hide = render.find("visible = false;");
    const auto early_return  = render.find("return;");
    REQUIRE(inactive_hide != std::string::npos);
    REQUIRE(early_return != std::string::npos);
    CHECK(inactive_hide < early_return);
    // Border/label update only appear after the early return (i.e. gated on active).
    const auto border = render.find("DrawScreenRectEvent_buffer.push_back(");
    REQUIRE(border != std::string::npos);
    CHECK(border > early_return);
    // Active: border spans screen_size(), mode text built via mode_label(), then shown.
    CHECK(render.contains("editor_screen_size()"));
    CHECK(render.contains("editor_mode_label("));
    CHECK(render.contains("visible = true;"));
}

TEST_CASE("Codegen EnTT: editor projected traits generate registry helpers", "[codegen-entt][stdlib][editor]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.editor\n"
        "pub event tick:\n"
        "    dt: float\n"
        "pub enum GizmoMode:\n"
        "    Select\n"
        "    Translate\n"
        "pub trait EditorGizmo2D:\n"
        "    var mode: GizmoMode = GizmoMode.Translate\n"
        "    var color: color = #00FF00FF\n"
        "    var size: float = 1.0\n"
        "pub trait EditorGizmo3D:\n"
        "    var mode: GizmoMode = GizmoMode.Translate\n"
        "    var color: color = #00FF00FF\n"
        "    var size: float = 1.0\n"
        "rule Gizmo2D:\n"
        "    each:\n"
        "        EditorGizmo2D\n"
        "    on tick:\n"
        "        project EditorGizmo2D:\n"
        "            mode = GizmoMode.Translate\n"
        "            color = #00FF00FF\n"
        "            size = 1.0\n"
        "        project EditorGizmo3D:\n"
        "            mode = GizmoMode.Translate\n"
        "            color = #00FF00FF\n"
        "            size = 1.0\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);

    CHECK(code.contains("project_trait<::cactus_gen::EditorGizmo2D>"));
    CHECK(code.contains("project_trait<::cactus_gen::EditorGizmo3D>"));
}

TEST_CASE("Codegen EnTT: editor extern rules generate correct dispatch calls",
          "[codegen-entt][stdlib][editor][extern-rule]") {
    // GizmoRenderer2D/3D and EditorTemplatePalette stopped being compiler-owned extern rules
    // (editor-declarative-rendering) — EditorPropertyPanel is the sole remaining one now; its
    // own coverage is task 6/7's dedicated EditorTemplatePalette/EditorHUDOverlay tests plus
    // the real editor-test.cactus/editor-3d example compiles.
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.editor\n"
        "pub event tick:\n"
        "    dt: float\n"
        "pub enum GizmoMode:\n"
        "    Select\n"
        "pub trait EditorState:\n"
        "    var active: bool = true\n"
        "    var mode: GizmoMode = GizmoMode.Select\n"
        "pub extern rule EditorPropertyPanel:\n"
        "    each:\n"
        "        EditorState\n"
        "    on tick:\n"
        "        reads:\n"
        "            EditorState\n"
        "        effects:\n"
        "            editor\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);

    // EditorPropertyPanel should have a tick call (snake_case name)
    CHECK(code.contains("editor_property_panel_tick"));
}

// Replaces the old "GizmoRenderer3D emits grid wire boxes..." test, which asserted the hardcoded
// C++ geometry a compiler-owned GizmoRenderer3D extern rule used to emit — GizmoRenderer3D
// stopped being an extern rule entirely (editor-declarative-rendering); the geometry decision
// moved into the plain rule EditorGizmoRenderer3D, mirroring the EditorGizmoRenderer2D test above.
TEST_CASE("Codegen EnTT: EditorGizmoRenderer3D gates on is_editor_active and emits mode-specific debug-draw events",
          "[codegen-entt][stdlib][editor][debug-draw]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.editor\n"
        "use std.editor\n"
        "use std.debug as debug\n"
        "pub event render\n"
        "pub enum GizmoMode:\n"
        "    Select\n"
        "    Translate\n"
        "    Rotate\n"
        "    Scale\n"
        "pub trait EditorState:\n"
        "    var active: bool = true\n"
        "    var mode: GizmoMode = GizmoMode.Select\n"
        "pub entity Editor:\n"
        "    EditorState\n"
        "pub trait EditorSelected\n"
        "pub trait EditorGizmo3D:\n"
        "    var mode: GizmoMode = GizmoMode.Translate\n"
        "    var color: color = #00FF00FF\n"
        "    var size: float = 1.0\n"
        "trait WorldTransform:\n"
        "    var position: vec3\n"
        "    var rotation: quat\n"
        "    var scale: vec3\n"
        "pub event DrawDebugLine3D:\n"
        "    start: vec3\n"
        "    end: vec3\n"
        "    color: color\n"
        "pub event DrawDebugWireBox3D:\n"
        "    center: vec3\n"
        "    size: vec3\n"
        "    color: color\n"
        "pub event DrawDebugCircle3D:\n"
        "    center: vec3\n"
        "    radius: float\n"
        "    normal: vec3\n"
        "    color: color\n"
        "pub extern func active_mode() GizmoMode\n"
        "pub extern func is_editor_active() bool\n"
        "rule EditorGizmoRenderer3D:\n"
        "    each:\n"
        "        WorldTransform as xform\n"
        "        EditorSelected\n"
        "    on render:\n"
        "        if not is_editor_active():\n"
        "            return\n"
        "        let mode = active_mode()\n"
        "        project EditorGizmo3D:\n"
        "            mode = mode\n"
        "            color = #00FF00FF\n"
        "            size = 1.0\n"
        "        let origin = xform.position\n"
        "        emit DrawDebugWireBox3D:\n"
        "            center = origin\n"
        "            size = vec3(1.0, 1.0, 1.0)\n"
        "            color = #00FF00FF\n"
        "        if mode == GizmoMode.Translate or mode == GizmoMode.Scale:\n"
        "            emit DrawDebugLine3D:\n"
        "                start = origin\n"
        "                end = vec3(origin.x + 1.0, origin.y, origin.z)\n"
        "                color = #E62937FF\n"
        "        if mode == GizmoMode.Rotate:\n"
        "            emit DrawDebugCircle3D:\n"
        "                center = origin\n"
        "                radius = 1.0\n"
        "                normal = vec3(1.0, 0.0, 0.0)\n"
        "                color = #66BFFFFF\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto tick = generated_function(code, "void editor_gizmo_renderer3_d_on");
    // Early return when inactive: EditorSelected persists across an editor toggle-off, so the
    // rule can't rely on the filter alone to gate drawing.
    CHECK(tick.contains("editor_is_active(registry)"));
    // Mode drives both the projection and the mode-specific branches, not a hardcoded literal.
    CHECK(tick.contains("editor_active_mode(registry)"));
    CHECK(tick.contains("::cactus::runtime::entt_backend::project_trait<::cactus_gen::EditorGizmo3D>(registry, entity)"));
    CHECK(tick.contains(".mode = mode;"));
    // Always-drawn wire box, independent of mode.
    CHECK(tick.contains("DrawDebugWireBox3DEvent_buffer.push_back("));
    // Translate/scale axis line only inside the (mode == Translate || mode == Scale) branch;
    // circle only inside mode == Rotate.
    const auto translate_branch = tick.find("mode == ::cactus_gen::GizmoMode::Translate");
    REQUIRE(translate_branch != std::string::npos);
    const auto rotate_branch = tick.find("if (mode == ::cactus_gen::GizmoMode::Rotate) {");
    REQUIRE(rotate_branch != std::string::npos);
    CHECK(tick.find("DrawDebugLine3DEvent_buffer.push_back(", translate_branch) < rotate_branch);
    CHECK(tick.find("DrawDebugCircle3DEvent_buffer.push_back(", rotate_branch) != std::string::npos);

    // The rule is not implicitly attached to either legacy hook — linked phase metadata is
    // required to schedule it, same as any other rule.
    const auto render_project = generated_function(code, "void generated_render_project");
    CHECK(!render_project.contains("editor_gizmo_renderer3_d_render(registry)"));
    const auto update_project = generated_function(code, "void generated_update_project");
    CHECK(!update_project.contains("editor_gizmo_renderer3_d_render"));
}

TEST_CASE("Codegen EnTT: volume-transform editor program registers pos3d spawn impl and raycast impl",
          "[codegen-entt][stdlib][editor]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.editor\n"
        "trait LocalTransform:\n"
        "    var position: vec3\n"
        "    var rotation: quat\n"
        "    var scale: vec3\n"
        "trait WorldTransform:\n"
        "    var position: vec3\n"
        "    var rotation: quat\n"
        "    var scale: vec3\n"
        "trait ModelRenderer:\n"
        "    let model: model_id\n"
        "    var visible: bool = true\n"
        "trait EditorLocked\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);

    // Spawn impl writes the 3D position into both transform components
    CHECK(code.contains("register_editor_spawn_impl"));
    CHECK(code.contains("lt->position = pos3d"));
    CHECK(code.contains("wt->position = pos3d"));
    CHECK(!code.contains("wt->position = pos2d"));

    // Raycast impl tests scaled/translated model bounds and skips locked entities
    CHECK(code.contains("register_editor_raycast_impl"));
    CHECK(code.contains("model_bounds_box"));
    CHECK(code.contains("GetRayCollisionBox"));
    CHECK(
        code.contains("reg.view<::cactus_gen::WorldTransform, "
                      "::cactus_gen::ModelRenderer>(entt::exclude<::cactus_gen::EditorLocked>)"));
    // Exact distance ties go to the oldest model.
    CHECK(code.contains("cactus::runtime::entt_backend::Closest closest(reg);"));
}

TEST_CASE("Codegen EnTT: flat-transform editor program keeps pos2d spawn impl and no raycast impl",
          "[codegen-entt][stdlib][editor]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.editor\n"
        "trait LocalTransform:\n"
        "    var position: vec2\n"
        "    var rotation: float\n"
        "    var scale: vec2\n"
        "trait WorldTransform:\n"
        "    var position: vec2\n"
        "    var rotation: float\n"
        "    var scale: vec2\n"
        "trait EditorLocked\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);

    CHECK(code.contains("register_editor_spawn_impl"));
    CHECK(code.contains("lt->position = pos2d"));
    CHECK(code.contains("wt->position = pos2d"));
    CHECK(!code.contains("pos3d;"));
    CHECK(!code.contains("register_editor_raycast_impl"));
}

TEST_CASE("Codegen EnTT: volume editor program without ModelRenderer registers no raycast impl",
          "[codegen-entt][stdlib][editor]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.editor\n"
        "trait WorldTransform:\n"
        "    var position: vec3\n"
        "    var rotation: quat\n"
        "    var scale: vec3\n"
        "trait EditorLocked\n",
        program);

    auto code = CppEnttCodegen::generate(decorated);

    // Spawn impl still registers (WorldTransform only — no LocalTransform patch)
    CHECK(code.contains("register_editor_spawn_impl"));
    CHECK(code.contains("wt->position = pos3d"));
    CHECK(!code.contains("lt->position"));
    CHECK(!code.contains("register_editor_raycast_impl"));
}

static constexpr const char* kViewportTrait =
    "trait Viewport:\n"
    "    var x: float\n"
    "    var y: float\n"
    "    var width: float\n"
    "    var height: float\n"
    "    var depth: int\n"
    "    var clear: bool\n"
    "    var clear_color: color\n"
    "    var active: bool\n";

static constexpr const char* kCameraFlatTrait =
    "trait Camera:\n"
    "    var zoom: float\n"
    "    var offset: vec2\n"
    "    var rotation: float\n";

TEST_CASE("Codegen EnTT: std.camera.viewport emits viewport render loop and no camera-sync block",
          "[codegen-entt][camera][viewport]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string("use std.camera.viewport\n"
                                               "use std.camera.flat\n") +
                                       kViewportTrait + kCameraFlatTrait,
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);

    // Viewport loop is in generated_render_project
    CHECK(code.contains("registry.view<::cactus_gen::Viewport>()"));
    CHECK(code.contains("begin_viewport_draw("));
    CHECK(code.contains("end_viewport_draw();"));
    CHECK(code.contains("std::ranges::sort"));
    CHECK(code.contains("cactus_gen_vp.active"));
    CHECK(code.contains("cactus_gen_vp.depth"));

    // 2D camera set per viewport via translate helper
    CHECK(code.contains("cactus_gen_translate_camera_2d"));
    CHECK(code.contains("set_active_camera_2d"));

    // No legacy camera-sync block in generated_update_project
    CHECK(!code.contains("cactus_gen_cam.active"));
    CHECK(!code.contains("registry.view<Camera>()"));

    // #include <algorithm> is present for std::sort
    CHECK(code.contains("#include <algorithm>"));
}

TEST_CASE("Codegen EnTT: viewport loop sorts by depth (lower depth first)", "[codegen-entt][camera][viewport]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string("use std.camera.viewport\n") + kViewportTrait, program);

    const auto code = CppEnttCodegen::generate(decorated);

    // Depth-ordered collection and sort
    CHECK(code.contains("static std::vector<std::pair<int,entt::entity>> cactus_gen_vps"));
    CHECK(code.contains("cactus_gen_vps.emplace_back(cactus_gen_vp.depth, cactus_gen_vp_e)"));
    CHECK(code.contains("std::ranges::sort(cactus_gen_vps)"));
}

TEST_CASE("Codegen EnTT: viewport loop emits clear and no-clear paths", "[codegen-entt][camera][viewport]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string("use std.camera.viewport\n") + kViewportTrait, program);

    const auto code = CppEnttCodegen::generate(decorated);

    // The runtime clears a viewport that asks for it, on screen or in its surface.
    CHECK(code.contains("cactus_gen_vp.clear, cactus_gen_vp.clear_color, false)"));
}

TEST_CASE("Codegen EnTT: viewport loop emits scissor for each viewport (split-screen)",
          "[codegen-entt][camera][viewport]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string("use std.camera.viewport\n"
                                               "use std.camera.flat\n") +
                                       kViewportTrait + kCameraFlatTrait,
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);

    // Each viewport iteration sets scissor region based on normalized rect
    CHECK(code.contains("viewport_pixel_rect(cactus_gen_vp, cactus_gen_sw, cactus_gen_sh)"));
    // The runtime scissors drawing to the viewport's rectangle.
    CHECK(code.contains("begin_viewport_draw(cactus_gen_vp_ent, cactus_gen_rect,"));

    // Per-viewport camera is set with the entity's Camera component
    CHECK(code.contains("registry.all_of<::cactus_gen::Camera>(cactus_gen_vp_ent)"));
    CHECK(code.contains("cactus_gen_translate_camera_2d(cactus_gen_cam, cactus_gen_sw, cactus_gen_sh)"));
}

TEST_CASE("Codegen EnTT: Camera trait no longer has active field after multi-viewport change",
          "[codegen-entt][camera][viewport]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.camera.flat\n"
        "trait Camera:\n"
        "    var zoom: float\n"
        "    var offset: vec2\n"
        "    var rotation: float\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);

    // Camera struct without active field — no camera-sync block is emitted
    CHECK(!code.contains("cactus_gen_cam.active"));
    // Camera struct is still generated
    CHECK(code.contains("struct Camera"));
}

// ── Query expression backend codegen tests ──────────────────────────────────

static const char* const kQueryPreamble =
    "use std.query as query\n"
    "pub event tick:\n"
    "    dt: float\n"
    "trait Boss:\n"
    "    var hp: int\n"
    "trait Enemy:\n"
    "    var hp: int\n"
    "trait Dead\n";

TEST_CASE("Codegen EnTT: query.exists lowers to entt view begin/end check", "[codegen-entt][query]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string(kQueryPreamble) +
                                       "rule S:\n"
                                       "    on tick:\n"
                                       "        if query.exists[Boss]():\n"
                                       "            let x = 1\n",
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("registry.view<::cactus_gen::Boss>()"));
    CHECK(code.contains("view.begin() != view.end()"));
}

TEST_CASE("Codegen EnTT: query.exists with negation lowers to excluded view", "[codegen-entt][query]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string(kQueryPreamble) +
                                       "rule S:\n"
                                       "    on tick:\n"
                                       "        if query.exists[Enemy, not Dead]():\n"
                                       "            let x = 1\n",
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("registry.view<::cactus_gen::Enemy>(entt::exclude<::cactus_gen::Dead>)"));
}

TEST_CASE("Codegen EnTT: query.count lowers to counting loop", "[codegen-entt][query]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string(kQueryPreamble) +
                                       "rule S:\n"
                                       "    on tick:\n"
                                       "        let n = query.count[Enemy, not Dead]()\n",
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("registry.view<::cactus_gen::Enemy>(entt::exclude<::cactus_gen::Dead>)"));
    CHECK(code.contains("std::ranges::distance"));
}

TEST_CASE("Codegen EnTT: query.first lowers to an oldest-match scan", "[codegen-entt][query]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string(kQueryPreamble) +
                                       "rule S:\n"
                                       "    on tick:\n"
                                       "        let t = query.first[Boss]()\n",
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::entt_backend::oldest(registry, registry.view<::cactus_gen::Boss>())"));
}

TEST_CASE("Codegen EnTT: query.all lowers to a creation-ordered snapshot", "[codegen-entt][query]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string(kQueryPreamble) +
                                       "rule S:\n"
                                       "    on tick:\n"
                                       "        let all = query.all[Enemy]()\n",
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains(
        "cactus::runtime::entt_backend::creation_ordered(registry, registry.view<::cactus_gen::Enemy>())"));
}

TEST_CASE("Codegen EnTT: query.children lowers to the runtime children walk", "[codegen-entt][query][hierarchy]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.query as query\n"
        "pub event tick:\n"
        "    dt: float\n"
        "trait Selection:\n"
        "    var parent: entity_id\n"
        "trait Node\n"
        "trait Hidden\n"
        "rule CollectChildren:\n"
        "    each:\n"
        "        Selection\n"
        "    on tick:\n"
        "        let snapshot = query.children[Node, not Hidden](of = parent)\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const std::string call =
        "cactus::runtime::entt_backend::hierarchy_children(registry, "
        "cactus::runtime::entt_backend::hierarchy_index<Parent>(registry), selection_comp.parent, "
        "registry.view<Parent, ::cactus_gen::Node>(entt::exclude<::cactus_gen::Hidden>))";
    CHECK(code.contains(call));
    // The handler body is shared by both dispatch sites, so the call appears once.
    CHECK(count_occurrences(code, call) == 1);
}

TEST_CASE("Codegen EnTT: hierarchy traversals lower to the runtime forest walk", "[codegen-entt][query][hierarchy]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.query as query\n"
        "pub event tick:\n"
        "    dt: float\n"
        "trait Node\n"
        "trait Hidden\n"
        "rule Traverse:\n"
        "    on tick:\n"
        "        let preorder = query.hierarchy_preorder[Node, not Hidden]()\n"
        "        let postorder = query.hierarchy_postorder[Node, not Hidden]()\n",
        program);

    const auto code         = CppEnttCodegen::generate(decorated);
    const std::string index = "cactus::runtime::entt_backend::hierarchy_index<Parent>(registry)";
    CHECK(code.contains("cactus::runtime::entt_backend::hierarchy_order(registry, " + index +
                        ", registry.view<::cactus_gen::Node>(entt::exclude<::cactus_gen::Hidden>), false)"));
    CHECK(code.contains("cactus::runtime::entt_backend::hierarchy_order(registry, " + index +
                        ", registry.view<::cactus_gen::Node>(entt::exclude<::cactus_gen::Hidden>), true)"));
    CHECK_FALSE(code.contains("visited.insert"));
}

static const char* const kChildLoopPreamble =
    "use std.query as query\n"
    "pub extern event frame:\n"
    "    dt: float\n"
    "phase tick:\n"
    "    from:\n"
    "        frame\n"
    "trait Panel:\n"
    "    var count: int\n"
    "trait Node\n"
    "trait Hidden\n";

TEST_CASE("Codegen EnTT: a child loop walks the sibling links without a snapshot",
          "[codegen-entt][query][hierarchy]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string(kChildLoopPreamble) +
                                       "rule CountChildren:\n"
                                       "    each:\n"
                                       "        Panel as panel\n"
                                       "    on tick:\n"
                                       "        for child in query.children[Node, not Hidden](of = self):\n"
                                       "            panel.count += 1\n",
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("for ([[maybe_unused]] const auto child : cactus::runtime::entt_backend::HierarchyChildren("
                        "registry, cactus::runtime::entt_backend::hierarchy_index<Parent>(registry), entity, "
                        "registry.view<Parent, ::cactus_gen::Node>(entt::exclude<::cactus_gen::Hidden>))) {"));
    CHECK_FALSE(code.contains("hierarchy_children("));
}

TEST_CASE("Codegen EnTT: a child loop keeps the snapshot when the handler projects a filter trait",
          "[codegen-entt][query][hierarchy]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string(kChildLoopPreamble) +
                                       "rule HideChildren:\n"
                                       "    each:\n"
                                       "        Panel\n"
                                       "    on tick:\n"
                                       "        for child in query.children[Node, not Hidden](of = self):\n"
                                       "            project Hidden to child\n",
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::entt_backend::hierarchy_children(registry, "));
    CHECK_FALSE(code.contains("HierarchyChildren("));
}

TEST_CASE("Codegen EnTT: a traversal loop reuses per-call-site storage", "[codegen-entt][query][hierarchy]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string(kChildLoopPreamble) +
                                       "rule Visit:\n"
                                       "    each:\n"
                                       "        Panel as panel\n"
                                       "    on tick:\n"
                                       "        for item in query.hierarchy_postorder[Node]():\n"
                                       "            panel.count += 1\n",
                                   program);

    const auto code   = CppEnttCodegen::generate(decorated);
    const auto buffer = extract_temp_name(code, "foreach_buffer_");
    REQUIRE_FALSE(buffer.empty());
    CHECK(code.contains("static thread_local cactus::runtime::entt_backend::HierarchyTraversalBuffer " + buffer +
                        ";"));
    CHECK(code.contains("cactus::runtime::entt_backend::hierarchy_order(registry, "
                        "cactus::runtime::entt_backend::hierarchy_index<Parent>(registry), "
                        "registry.view<::cactus_gen::Node>(), true, " +
                        buffer + ")"));
}

TEST_CASE("Codegen EnTT: query.parent lowers to Parent component try_get", "[codegen-entt][query]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.query as query\n"
        "pub event tick:\n"
        "    dt: float\n"
        "trait Child:\n"
        "    var child_id: entity_id\n"
        "rule S:\n"
        "    each:\n"
        "        Child\n"
        "    on tick:\n"
        "        let p = query.parent(of = child_id)\n",
        program);

    const auto code                  = CppEnttCodegen::generate(decorated);
    const auto parent_component_name = extract_temp_name(code, "cactus_gen_parent_component_");
    REQUIRE_FALSE(parent_component_name.empty());
    CHECK(code.contains("registry.try_get<Parent>"));
    CHECK(code.contains(parent_component_name + "->parent"));
    CHECK(code.contains("entt::entity{entt::null}"));
}

TEST_CASE("Codegen EnTT: fully qualified std.query path is lowered correctly", "[codegen-entt][query]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.query\n"
        "pub event tick:\n"
        "    dt: float\n"
        "trait Boss:\n"
        "    var hp: int\n"
        "rule S:\n"
        "    on tick:\n"
        "        let t = std.query.first[Boss]()\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::entt_backend::oldest(registry, registry.view<::cactus_gen::Boss>())"));
}

static const char* const kFlatQueryPreamble =
    "use std.physics.flat.query as query\n"
    "pub event tick:\n"
    "    dt: float\n"
    "trait WorldTransform:\n"
    "    var position: vec2\n"
    "trait Enemy:\n"
    "    var hp: int\n"
    "trait Pickup\n"
    "trait Collected\n"
    "trait Wall\n";

TEST_CASE("Codegen EnTT: flat query.nearest lowers to WorldTransform distance search",
          "[codegen-entt][query][spatial]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string(kFlatQueryPreamble) +
                                       "rule S:\n"
                                       "    on tick:\n"
                                       "        let p = query.nearest[Enemy](from = tick.dt)\n",
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("registry.view<::cactus_gen::WorldTransform, ::cactus_gen::Enemy>()"));
    // call site delegates the search to the shared runtime helper instead of an inline loop
    CHECK(code.contains("cactus::runtime::entt_backend::query_nearest("));
    CHECK(code.contains("registry.get<::cactus_gen::WorldTransform>(e).position"));
    // no reserved double-leading-underscore locals at the call site
    CHECK(!code.contains("cactus_gen_best"));
    CHECK(!code.contains("cactus_gen_from"));
}

TEST_CASE("Codegen EnTT: flat query.overlap_box excludes negative filter matches", "[codegen-entt][query][spatial]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        std::string(kFlatQueryPreamble) +
            "rule S:\n"
            "    on tick:\n"
            "        let p = query.overlap_box[Pickup, not Collected](center = tick.dt, size = tick.dt)\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains(
        "registry.view<::cactus_gen::WorldTransform, ::cactus_gen::Pickup>(entt::exclude<::cactus_gen::Collected>)"));
    CHECK(code.contains("cactus::runtime::entt_backend::query_overlap_box("));
    CHECK(code.contains("registry.get<::cactus_gen::WorldTransform>(e).position"));
    CHECK(!code.contains("cactus_gen_ct"));
    CHECK(!code.contains("cactus_gen_sz"));
}

TEST_CASE("Codegen EnTT: flat query.overlap_circle lowers to radius-based search", "[codegen-entt][query][spatial]") {
    ProgramNode program;
    auto decorated =
        full_pipeline(std::string(kFlatQueryPreamble) +
                          "rule S:\n"
                          "    on tick:\n"
                          "        let hits = query.overlap_circle[Enemy](center = tick.dt, radius = tick.dt)\n",
                      program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("registry.view<::cactus_gen::WorldTransform, ::cactus_gen::Enemy>()"));
    CHECK(code.contains("cactus::runtime::entt_backend::query_overlap_circle("));
    CHECK(code.contains("registry.get<::cactus_gen::WorldTransform>(e).position"));
    CHECK(!code.contains("cactus_gen_rad"));
}

TEST_CASE("Codegen EnTT: flat query.raycast lowers to directional hit search", "[codegen-entt][query][spatial]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        std::string(kFlatQueryPreamble) +
            "rule S:\n"
            "    on tick:\n"
            "        let hit = query.raycast[Wall](origin = tick.dt, dir = tick.dt, max_dist = tick.dt)\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("registry.view<::cactus_gen::WorldTransform, ::cactus_gen::Wall>()"));
    CHECK(code.contains("cactus::runtime::entt_backend::query_raycast("));
    CHECK(code.contains("registry.get<::cactus_gen::WorldTransform>(e).position"));
    CHECK(!code.contains("cactus_gen_proj"));
    CHECK(!code.contains("cactus_gen_best"));
}

static const char* const kVolumeQueryPreamble =
    "use std.physics.volume.query as query\n"
    "pub event tick:\n"
    "    dt: float\n"
    "trait WorldTransform:\n"
    "    var position: vec3\n"
    "trait Enemy:\n"
    "    var hp: int\n"
    "trait Pickup\n";

TEST_CASE("Codegen EnTT: volume query.nearest lowers to 3D distance search", "[codegen-entt][query][spatial][3d]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string(kVolumeQueryPreamble) +
                                       "rule S:\n"
                                       "    on tick:\n"
                                       "        let e = query.nearest[Enemy](from = tick.dt)\n",
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("registry.view<::cactus_gen::WorldTransform, ::cactus_gen::Enemy>()"));
    CHECK(code.contains("cactus::runtime::entt_backend::query_nearest("));
    CHECK(code.contains("registry.get<::cactus_gen::WorldTransform>(e).position"));
    CHECK(!code.contains("cactus_gen_dz"));
    CHECK(!code.contains("cactus_gen_best"));
}

TEST_CASE("Codegen EnTT: volume query.overlap_sphere lowers to 3D radius search",
          "[codegen-entt][query][spatial][3d]") {
    ProgramNode program;
    auto decorated =
        full_pipeline(std::string(kVolumeQueryPreamble) +
                          "rule S:\n"
                          "    on tick:\n"
                          "        let hits = query.overlap_sphere[Enemy](center = tick.dt, radius = tick.dt)\n",
                      program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("registry.view<::cactus_gen::WorldTransform, ::cactus_gen::Enemy>()"));
    CHECK(code.contains("cactus::runtime::entt_backend::query_overlap_sphere("));
    CHECK(code.contains("registry.get<::cactus_gen::WorldTransform>(e).position"));
    CHECK(!code.contains("cactus_gen_dz"));
    CHECK(!code.contains("cactus_gen_ct"));
}

// ── Hierarchical entity templates (dsl-hierarchical-entity-templates) ───────

static const std::string& hierarchy_source_prefix() {
    static const std::string value =
        "pub event tick:\n"
        "    dt: float\n"
        "trait Parent:\n"
        "    var parent: entity_id\n"
        "trait Tag:\n"
        "    var value: int = 0\n"
        "trait Growth:\n"
        "    var target_scale: float = 1.0\n"
        "template Rig:\n"
        "    Tag\n"
        "    children:\n"
        "        entity Socket:\n"
        "            Tag:\n"
        "                value = 1\n"
        "            children:\n"
        "                entity Gem:\n"
        "                    Growth\n";
    return value;
}

TEST_CASE("Codegen EnTT: hierarchical template emits per-node helpers and canonical wrapper",
          "[codegen-entt][hierarchy]") {
    ProgramNode program;
    auto decorated  = full_pipeline(hierarchy_source_prefix(), program);
    const auto code = CppEnttCodegen::generate(decorated);

    CHECK(code.contains("static entt::entity create_node(entt::registry& registry)"));
    CHECK(code.contains("static entt::entity create_node_socket(entt::registry& registry)"));
    CHECK(code.contains("static entt::entity create_node_socket_gem(entt::registry& registry)"));

    const auto wrapper = generated_function(code, "entt::entity create_rig(entt::registry& registry)");
    CHECK(wrapper.contains("auto entity = ::cactus_gen::detail::rig_nodes::create_node(registry);"));
    CHECK(wrapper.contains("return entity;"));
}

TEST_CASE(
    "Codegen EnTT: hierarchical-root archetype's non-hinted node function delegates to its hinted "
    "counterpart",
    "[codegen-entt][hierarchy]") {
    ProgramNode program;
    auto decorated  = full_pipeline(hierarchy_source_prefix(), program);
    const auto code = CppEnttCodegen::generate(decorated);

    const auto wrapper = generated_function(code, "static entt::entity create_node(entt::registry& registry)");
    CHECK(wrapper ==
          "static entt::entity create_node(entt::registry& registry) {\n"
          "    return create_node_at(registry, cactus::runtime::entt_backend::create_entity(registry));\n"
          "}\n");
    // Not a second copy of create_rig__node_at's field-initialization statements.
    CHECK(!wrapper.contains("component"));
    CHECK(!wrapper.contains("registry.emplace<Tag>"));
}

TEST_CASE("Codegen EnTT: hierarchical creation assigns Parent to the immediate parent", "[codegen-entt][hierarchy]") {
    ProgramNode program;
    auto decorated  = full_pipeline(hierarchy_source_prefix(), program);
    const auto code = CppEnttCodegen::generate(decorated);

    const auto wrapper = generated_function(code, "entt::entity create_rig(entt::registry& registry)");
    // Direct child points at the root; grandchild points at the child, not the root.
    CHECK(wrapper.contains(
        "registry.emplace_or_replace<::cactus_gen::Parent>(child_0, ::cactus_gen::Parent{.parent = entity});"));
    CHECK(wrapper.contains(
        "registry.emplace_or_replace<::cactus_gen::Parent>(child_0_0, ::cactus_gen::Parent{.parent = child_0});"));
    // The root never receives a generated Parent relation.
    CHECK(!wrapper.contains("Parent>(entity"));
}

TEST_CASE("Codegen EnTT: hierarchical creation is parent-first preorder", "[codegen-entt][hierarchy]") {
    ProgramNode program;
    auto decorated  = full_pipeline(hierarchy_source_prefix() +
                                        "template Pair:\n"
                                        "    Tag\n"
                                        "    children:\n"
                                        "        entity First:\n"
                                        "            Tag\n"
                                        "            children:\n"
                                        "                entity Deep:\n"
                                        "                    Tag\n"
                                        "        entity Second:\n"
                                        "            Tag\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);

    const auto wrapper = generated_function(code, "entt::entity create_pair(entt::registry& registry)");
    const auto root    = wrapper.find("::cactus_gen::detail::pair_nodes::create_node(registry)");
    const auto first   = wrapper.find("::cactus_gen::detail::pair_nodes::create_node_first(registry)");
    const auto deep    = wrapper.find("::cactus_gen::detail::pair_nodes::create_node_first_deep(registry)");
    const auto second  = wrapper.find("::cactus_gen::detail::pair_nodes::create_node_second(registry)");
    REQUIRE(root != std::string::npos);
    REQUIRE(first != std::string::npos);
    REQUIRE(deep != std::string::npos);
    REQUIRE(second != std::string::npos);
    // Root, then first child and its whole subtree, then the next sibling.
    CHECK(root < first);
    CHECK(first < deep);
    CHECK(deep < second);
}

TEST_CASE("Codegen EnTT: override-free spawn of hierarchical template calls canonical wrapper and returns root",
          "[codegen-entt][hierarchy]") {
    ProgramNode program;
    auto decorated  = full_pipeline(hierarchy_source_prefix() +
                                        "rule S:\n"
                                        "    on tick:\n"
                                        "        let root = spawn Rig:\n"
                                        "            Tag:\n"
                                        "                value = 3\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);

    const auto spawned_name = extract_temp_name(code, "cactus_gen_spawned_");
    REQUIRE_FALSE(spawned_name.empty());
    CHECK(code.contains("auto " + spawned_name + " = ::cactus_gen::detail::create_rig(registry);"));
    CHECK(code.contains("return " + spawned_name + ";"));
}

TEST_CASE("Codegen EnTT: spawn with child overrides expands inline per node", "[codegen-entt][hierarchy]") {
    ProgramNode program;
    auto decorated  = full_pipeline(hierarchy_source_prefix() +
                                        "rule S:\n"
                                        "    on tick:\n"
                                        "        let root = spawn Rig:\n"
                                        "            Tag:\n"
                                        "                value = 3\n"
                                        "            children:\n"
                                        "                Socket:\n"
                                        "                    Tag:\n"
                                        "                        value = 4\n"
                                        "                    children:\n"
                                        "                        Gem:\n"
                                        "                            Growth:\n"
                                        "                                target_scale = 2.0\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);

    const auto spawned_name = extract_temp_name(code, "cactus_gen_spawned_");
    REQUIRE_FALSE(spawned_name.empty());

    // Inline expansion uses the per-node helpers, not the canonical wrapper.
    CHECK(code.contains("auto " + spawned_name + " = ::cactus_gen::detail::rig_nodes::create_node(registry);"));
    CHECK(code.contains("auto child_0 = ::cactus_gen::detail::rig_nodes::create_node_socket(registry);"));
    CHECK(code.contains("registry.emplace_or_replace<::cactus_gen::Parent>(child_0, ::cactus_gen::Parent{.parent = " +
                        spawned_name + "});"));
    CHECK(code.contains("auto child_0_0 = ::cactus_gen::detail::rig_nodes::create_node_socket_gem(registry);"));
    CHECK(code.contains(
        "registry.emplace_or_replace<::cactus_gen::Parent>(child_0_0, ::cactus_gen::Parent{.parent = child_0});"));
    // Per-node overrides applied to the matching created entity.
    CHECK(code.contains("registry.try_get<::cactus_gen::Tag>(child_0)"));
    CHECK(code.contains("registry.try_get<::cactus_gen::Growth>(child_0_0)"));
    CHECK(code.contains("return " + spawned_name + ";"));
}

TEST_CASE("Codegen EnTT: hierarchical load-time entity creates descendants in setup", "[codegen-entt][hierarchy]") {
    ProgramNode program;
    auto decorated  = full_pipeline(hierarchy_source_prefix() +
                                        "entity Rig1 from Rig:\n"
                                        "    Tag:\n"
                                        "        value = 5\n"
                                        "    children:\n"
                                        "        Socket:\n"
                                        "            Tag:\n"
                                        "                value = 7\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);

    // generated_init_project fills the pre-allocated root through the entity wrapper, which expands the tree.
    CHECK(code.contains(
        "::cactus_gen::detail::test::create_rig1_at(registry, ::cactus_gen::detail::generated_named_slots().test.Rig1);"));
    const auto at_wrapper = generated_function(code, "entt::entity create_rig1_at(entt::registry& registry");
    CHECK(at_wrapper.contains("::cactus_gen::detail::test::rig1_nodes::create_node_socket(registry)"));
    const auto wrapper = generated_function(code, "entt::entity create_rig1(entt::registry& registry)");
    CHECK(wrapper.contains("::cactus_gen::detail::test::rig1_nodes::create_node_socket(registry)"));
    CHECK(wrapper.contains(
        "registry.emplace_or_replace<::cactus_gen::Parent>(child_0, ::cactus_gen::Parent{.parent = entity});"));
    // Child override value is baked into the per-node helper.
    const auto socket_fn =
        generated_function(code, "namespace cactus_gen::detail::test::rig1_nodes {\nstatic entt::entity create_node_socket(");
    CHECK(socket_fn.contains("component.value = 7"));
}

TEST_CASE("Codegen EnTT: destroy cascade code coexists with hierarchical creation", "[codegen-entt][hierarchy]") {
    ProgramNode program;
    auto decorated  = full_pipeline(hierarchy_source_prefix() +
                                        "rule S:\n"
                                        "    each:\n"
                                        "        Tag\n"
                                        "    on tick:\n"
                                        "        destroy self\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);

    // The existing Parent-based recursive destroy support keys off the Parent
    // trait, which hierarchical templates rely on unchanged.
    CHECK(code.contains("cactus::runtime::entt_backend::hierarchy_index<::cactus_gen::Parent>(registry), entity);"));
}

// ── 5.1: Key constant mapping and new extern declarations ───────────────────

TEST_CASE("Codegen EnTT: Key.Shift/Minus/Equal/F map to correct raylib constants", "[codegen-entt][input][editor]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub event input\n"
        "use std.input as inp\n"
        "input PanMod: button\n"
        "    key = inp.Key.Shift\n"
        "input ZoomIn: button\n"
        "    key = inp.Key.Equal\n"
        "input ZoomOut: button\n"
        "    key = inp.Key.Minus\n"
        "input FrameSel: button\n"
        "    key = std.input.Key.F\n",
        program,
        std_input_imports());

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("KEY_LEFT_SHIFT"));
    CHECK(code.contains("KEY_EQUAL"));
    CHECK(code.contains("KEY_MINUS"));
    CHECK(code.contains("KEY_F"));
}

TEST_CASE("Codegen EnTT: std.input mouse_delta and wheel_delta lower to correct runtime calls",
          "[codegen-entt][editor][stdlib]") {
    ProgramNode program;
    // input.wheel_delta() and input.mouse_delta() are qualified calls on the
    // std.input module and must lower to the prefixed runtime symbols.
    auto decorated = full_pipeline(
        "use std.editor\n"
        "use std.input\n"
        "pub event tick\n"
        "trait Rig:\n"
        "    var active: bool\n"
        "rule NavPoll:\n"
        "    each:\n"
        "        Rig\n"
        "    on tick:\n"
        "        let _w = input.wheel_delta()\n"
        "        let _d = input.mouse_delta()\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto rule = generated_function(code, "void nav_poll_on");
    CHECK(rule.contains("cactus::runtime::entt_backend::editor_wheel_delta()"));
    CHECK(rule.contains("cactus::runtime::entt_backend::editor_mouse_delta_screen()"));
}

// ── 5.3: editor_consume generates correct runtime call ───────────────────────

TEST_CASE("Codegen EnTT: input.consume call generates runtime consume invocation", "[codegen-entt][editor][stdlib]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.editor\n"
        "pub event input\n"
        "use std.input as inp\n"
        "input NavDrag: button\n"
        "    mouse = inp.MouseButton.Right\n"
        "trait EditorSt:\n"
        "    var active: bool = true\n"
        "rule EditorInputConsume:\n"
        "    each:\n"
        "        EditorSt\n"
        "    on input:\n"
        "        input.consume(NavDrag)\n",
        program,
        std_input_imports());

    const auto code = CppEnttCodegen::generate(decorated);
    const auto rule = generated_function(code, "void editor_input_consume_on");
    // The call must pass K_NAV_DRAG (the generated enum constant) to editor_consume.
    CHECK(rule.contains("cactus::runtime::entt_backend::editor_consume(::cactus_gen::detail::K_NAV_DRAG)"));
}

// ── 5.4: Camera rig lifecycle registration in generated_init_project ─────────

static constexpr const char* kCameraVolumeTrait =
    "trait Camera:\n"
    "    var fov_y: float\n"
    "    var near: float\n"
    "    var far: float\n";

static constexpr const char* kWorldTransformVolumeTrait =
    "trait WorldTransform:\n"
    "    var position: vec3\n"
    "    var rotation: quat\n"
    "    var scale: vec3\n";

TEST_CASE("Codegen EnTT: 2D editor+viewport program registers 2D camera rig lifecycle impls",
          "[codegen-entt][editor][camera-rig]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string("use std.editor\n"
                                               "use std.camera.viewport\n"
                                               "use std.camera.flat\n") +
                                       kViewportTrait + kCameraFlatTrait,
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto init = generated_function(code, "void generated_init_project");

    // Enter and exit impls are always registered together
    CHECK(init.contains("register_editor_camera_enter_impl"));
    CHECK(init.contains("register_editor_camera_exit_impl"));

    // Enter impl captures 2D pose and spawns rig with EditorCamera2D
    CHECK(init.contains("EditorCamera2D{.view_center"));
    CHECK(init.contains(".min_zoom = 0.05F"));
    CHECK(init.contains(".max_zoom = 20.0F"));
    CHECK(init.contains("set_editor_saved_viewports"));

    // Exit impl destroys rig and restores viewports
    CHECK(init.contains("release_entity(reg, rig)"));
    CHECK(init.contains("cactus_gen_vp->active = true"));

    // 2D apply impl writes zoom and offset back to rig Camera
    CHECK(init.contains("register_editor_apply_camera_2d_impl"));
    CHECK(init.contains("cactus_gen_cam->zoom = zoom"));
    CHECK(init.contains("cactus_gen_cam->offset = view_center"));

    // No 3D impls without uses_volume
    CHECK(!init.contains("register_editor_apply_camera_3d_impl"));
}

TEST_CASE("Codegen EnTT: 3D editor+viewport program registers 3D camera rig lifecycle impls",
          "[codegen-entt][editor][camera-rig]") {
    ProgramNode program;
    auto decorated = full_pipeline(std::string("use std.editor\n"
                                               "use std.camera.viewport\n"
                                               "use std.camera.volume\n") +
                                       kViewportTrait + kCameraVolumeTrait + kWorldTransformVolumeTrait,
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto init = generated_function(code, "void generated_init_project");

    // Enter impl derives orbit state from camera pose
    CHECK(init.contains("register_editor_camera_enter_impl"));
    CHECK(init.contains("cactus::runtime::stdlib::math::atan2(-cactus_gen_dx, -cactus_gen_dz)"));  // yaw derivation
    CHECK(init.contains("cactus::runtime::stdlib::math::atan2(cactus_gen_sin_pitch, "));   // pitch derivation
    CHECK(init.contains("EditorCamera3D{.focus"));
    CHECK(init.contains(".orbit_speed = 0.005F"));
    CHECK(init.contains(".min_pitch = -1.5F"));
    CHECK(init.contains(".max_pitch = 1.5F"));
    CHECK(init.contains(".min_distance = 0.1F"));
    CHECK(init.contains(".max_distance = 1000.0F"));

    // Exit impl destroys rig
    CHECK(init.contains("register_editor_camera_exit_impl"));
    CHECK(init.contains("release_entity(reg, rig)"));

    // 3D apply impl writes position and rotation to rig WorldTransform (5.5 clamping driven by these writes)
    CHECK(init.contains("register_editor_apply_camera_3d_impl"));
    CHECK(init.contains("cactus_gen_wt->position = position"));
    CHECK(init.contains("cactus_gen_wt->rotation = rotation"));

    // Entity position impl returns WorldTransform.position
    CHECK(init.contains("register_editor_entity_position_3d_impl"));
    CHECK(init.contains("return cactus_gen_wt->position"));

    // No 2D-specific impls without uses_flat
    CHECK(!init.contains("register_editor_apply_camera_2d_impl"));
}

// ── 5.5: Camera and transform projection lowering ─────────────────────────

TEST_CASE("Codegen EnTT: std.camera.flat projection helpers lower to correct runtime calls",
          "[codegen-entt][editor][stdlib]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.camera.flat as camera2d\n"
        "pub event tick\n"
        "trait Scene:\n"
        "    var active: bool\n"
        "rule Project2D:\n"
        "    each:\n"
        "        Scene\n"
        "    on tick:\n"
        "        let _wp = camera2d.screen_to_world(vec2(0.0, 0.0))\n"
        "        let _wd = camera2d.screen_delta_to_world(vec2(1.0, 0.0))\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto rule = generated_function(code, "void project2_d_on");
    CHECK(rule.contains("cactus::runtime::entt_backend::editor_screen_to_world_2d("));
    CHECK(rule.contains("cactus::runtime::entt_backend::screen_delta_to_world_2d("));
}

TEST_CASE("Codegen EnTT: std.transform.flat world_position injects registry as first argument",
          "[codegen-entt][editor][stdlib]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.transform.flat as transform2d\n"
        "pub event tick\n"
        "trait Selection:\n"
        "    var sel: entity_id\n"
        "rule GetPos:\n"
        "    each:\n"
        "        Selection\n"
        "    on tick:\n"
        "        let _pos = transform2d.world_position(sel)\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto rule = generated_function(code, "void get_pos_on");
    CHECK(rule.contains("cactus::runtime::entt_backend::editor_entity_position_2d(registry,"));
}

TEST_CASE("Codegen EnTT: std.transform.flat world_position registers live-position impl without std.editor",
          "[codegen-entt][stdlib]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "use std.transform.flat as transform2d\n"
        "pub event tick\n"
        "trait WorldTransform:\n"
        "    var position: vec2\n"
        "trait Selection:\n"
        "    var sel: entity_id\n"
        "rule GetPos:\n"
        "    each:\n"
        "        Selection\n"
        "    on tick:\n"
        "        let _pos = transform2d.world_position(sel)\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto init = generated_function(code, "void generated_init_project");
    CHECK(init.contains("register_editor_entity_position_2d_impl"));
    CHECK(init.contains("return Vector2{.x = cactus_gen_wt->position.x, .y = cactus_gen_wt->position.y}"));
}

TEST_CASE("Codegen EnTT: std.transform.volume world_position registers live-position impl without std.editor",
          "[codegen-entt][stdlib]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        std::string("use std.transform.volume as transform3d\n"
                    "pub event tick\n") +
            kWorldTransformVolumeTrait +
            "trait Selection:\n"
            "    var sel: entity_id\n"
            "rule GetPos:\n"
            "    each:\n"
            "        Selection\n"
            "    on tick:\n"
            "        let _pos = transform3d.world_position(sel)\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto init = generated_function(code, "void generated_init_project");
    CHECK(init.contains("register_editor_entity_position_3d_impl"));
    CHECK(init.contains("return cactus_gen_wt->position"));
}

TEST_CASE("Codegen EnTT: clean-named editor extern func spawn_template lowers with registry injected",
          "[codegen-entt][editor][stdlib]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub event tick\n"
        "pub extern func spawn_template(template_name: string, position_2d: vec2, position_3d: vec3) entity_id\n"
        "trait Placer:\n"
        "    var result: entity_id\n"
        "rule PlaceTest:\n"
        "    each:\n"
        "        Placer\n"
        "    on tick:\n"
        "        result = spawn_template(\"Enemy\", vec2(0.0, 0.0), vec3(0.0, 0.0, 0.0))\n",
        program);

    decorated.funcs["spawn_template"].is_stdlib   = true;
    decorated.funcs["spawn_template"].module_name = "std.editor";

    const auto code = CppEnttCodegen::generate(decorated);
    const auto rule = generated_function(code, "void place_test_on");
    CHECK(rule.contains("cactus::runtime::entt_backend::editor_spawn_template(registry,"));
}

TEST_CASE("Codegen EnTT: same simple component name from different modules produces distinct C++ symbols",
          "[codegen-entt][canonical-identity]") {
    ResolvedTrait flat_wt;
    flat_wt.name        = "WorldTransform";
    flat_wt.module_name = "std.transform.flat";
    flat_wt.fields.push_back({.name = "position", .type = {.kind = TypeKind::Vec2, .name = "vec2"}, .is_var = true});

    ResolvedTrait vol_wt;
    vol_wt.name        = "WorldTransform";
    vol_wt.module_name = "std.transform.volume";
    vol_wt.fields.push_back({.name = "position", .type = {.kind = TypeKind::Vec3, .name = "vec3"}, .is_var = true});

    const auto flat_code = EnttComponentEmitter::emit_component(flat_wt);
    const auto vol_code  = EnttComponentEmitter::emit_component(vol_wt);

    CHECK(flat_code.contains("namespace cactus_gen::stdlib::transform::flat {\nstruct WorldTransform {"));
    CHECK(vol_code.contains("namespace cactus_gen::stdlib::transform::volume {\nstruct WorldTransform {"));
}

TEST_CASE("Codegen EnTT: user-defined trait with explicit module_name produces canonical C++ type",
          "[codegen-entt][canonical-identity]") {
    ResolvedTrait trait;
    trait.name        = "WorldTransform";
    trait.module_name = "game.transforms";
    trait.fields.push_back({.name = "position", .type = {.kind = TypeKind::Vec2, .name = "vec2"}, .is_var = true});

    const auto code = EnttComponentEmitter::emit_component(trait);
    CHECK(code.contains("namespace cactus_gen::game::transforms {\nstruct WorldTransform {"));
}

TEST_CASE("Codegen EnTT: rule function name uses canonical module prefix when program.module_name is set",
          "[codegen-entt][canonical-identity]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "trait Velocity:\n"
        "    var vx: float\n"
        "rule Move:\n"
        "    each:\n"
        "        Velocity\n"
        "    on tick:\n"
        "        vx = vx + tick.dt\n",
        program);
    decorated.module_name = "my.game";

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("namespace cactus_gen::detail::my::game {\nvoid move_on("));
}

TEST_CASE("Codegen EnTT: registry view uses canonical C++ type names for module-qualified traits",
          "[codegen-entt][canonical-identity]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "trait Position:\n"
        "    var x: float\n"
        "rule Move:\n"
        "    each:\n"
        "        Position\n"
        "    on tick:\n"
        "        x = x + tick.dt\n",
        program);
    decorated.traits.at("Position").module_name = "my.game";

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            const auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("registry.view<::cactus_gen::my::game::Position>()"));
            CHECK(code.contains("::cactus_gen::my::game::Position& game_position_comp"));
            CHECK(code.contains("game_position_comp.x"));
        }
    }
}

TEST_CASE("Codegen EnTT: stdlib func lowering falls back to program.funcs when no local use import",
          "[codegen-entt][canonical-identity][stdlib]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub event tick:\n"
        "    dt: float\n"
        "trait Value:\n"
        "    var x: float\n"
        "rule Demo:\n"
        "    each:\n"
        "        Value\n"
        "    on tick:\n"
        "        x = lerp(0.0, 10.0, 0.5)\n",
        program);

    ResolvedFunc lerp_func;
    lerp_func.name          = "lerp";
    lerp_func.module_name   = "std.math";
    lerp_func.is_stdlib     = true;
    lerp_func.is_extern     = true;
    decorated.funcs["lerp"] = lerp_func;

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("cactus::runtime::stdlib::math::lerp(0.0F, 10.0F, 0.5F)"));
}

TEST_CASE("Codegen EnTT: stdlib extern rule lowering uses canonical C++ names for module-qualified traits",
          "[codegen-entt][canonical-identity]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.render.meshes\n"
        "trait WorldTransform:\n"
        "    var position: vec3\n"
        "    var rotation: quat\n"
        "    var scale: vec3\n"
        "trait Renderer:\n"
        "    let mesh: mesh_id\n"
        "    let material: material_id\n"
        "    var visible: bool\n"
        "    var cast_shadow: bool\n"
        "    var color: color\n"
        "event tick\n"
        "extern rule MeshRenderer:\n"
        "    each:\n"
        "        WorldTransform\n"
        "        Renderer\n"
        "    on tick:\n"
        "        reads:\n"
        "            WorldTransform\n"
        "            Renderer\n",
        program);
    decorated.traits.at("WorldTransform").module_name = "std.transform.volume";
    decorated.traits.at("Renderer").module_name       = "std.render.meshes";

    const auto code = CppEnttCodegen::generate(decorated);
    const auto tick = generated_function(code, "void mesh_renderer_tick");
    CHECK(
        tick.contains("registry.view<::cactus_gen::stdlib::transform::volume::WorldTransform, "
                      "::cactus_gen::stdlib::render::meshes::Renderer>()"));
    CHECK(tick.contains("volume_world_transform_comp.position"));
    CHECK(tick.contains("meshes_renderer_comp.color"));
}

TEST_CASE("Codegen EnTT: ambiguous simple-name trait lookup fails loudly under canonical keys",
          "[codegen-entt][canonical-identity][editor]") {
    DecoratedProgram program;

    ResolvedTrait flat_wt;
    flat_wt.name         = "WorldTransform";
    flat_wt.module_name  = "std.transform.flat";
    flat_wt.canonical_id = "std.transform.flat.WorldTransform";
    flat_wt.fields.push_back({.name = "position", .type = {.kind = TypeKind::Vec2, .name = "vec2"}, .is_var = true});

    ResolvedTrait vol_wt;
    vol_wt.name         = "WorldTransform";
    vol_wt.module_name  = "std.transform.volume";
    vol_wt.canonical_id = "std.transform.volume.WorldTransform";
    vol_wt.fields.push_back({.name = "position", .type = {.kind = TypeKind::Vec3, .name = "vec3"}, .is_var = true});

    ResolvedTrait renderer;
    renderer.name         = "ModelRenderer";
    renderer.module_name  = "std.render.models";
    renderer.canonical_id = "std.render.models.ModelRenderer";
    renderer.fields.push_back({.name = "visible", .type = {.kind = TypeKind::Bool, .name = "bool"}, .is_var = true});

    program.traits["std.transform.flat.WorldTransform"]   = flat_wt;
    program.traits["std.transform.volume.WorldTransform"] = vol_wt;
    program.traits["std.render.models.ModelRenderer"]     = renderer;

    // Simple name carried by two distinct canonical ids → loud internal error.
    try {
        (void)EnttCodegenUtils::find_trait(program, "WorldTransform");
        FAIL("expected ambiguous trait lookup to throw");
    } catch (const std::runtime_error& e) {
        CHECK(std::string(e.what()).contains("WorldTransform"));
    }

    // Canonical ids resolve to their exact variant.
    const auto* flat = EnttCodegenUtils::find_trait(program, "std.transform.flat.WorldTransform");
    REQUIRE(flat != nullptr);
    CHECK(flat->fields.at(0).type.kind == TypeKind::Vec2);
    const auto* vol = EnttCodegenUtils::find_trait(program, "std.transform.volume.WorldTransform");
    REQUIRE(vol != nullptr);
    CHECK(vol->fields.at(0).type.kind == TypeKind::Vec3);

    // Unique simple names still resolve under canonical map keys.
    CHECK(EnttCodegenUtils::has_trait(program, "ModelRenderer"));
    const auto* mr = EnttCodegenUtils::find_trait(program, "ModelRenderer");
    REQUIRE(mr != nullptr);
    CHECK(mr->canonical_id == "std.render.models.ModelRenderer");
}

TEST_CASE("Codegen EnTT: main fills the frame's delta and a periodic phase's exact step",
          "[codegen-entt][phase-runtime][dsl-duration]") {
    ProgramNode program;
    const auto decorated = full_pipeline(
        "module game.clock\n"
        "pub extern event frame:\n"
        "    dt: float\n"
        "    delta: duration\n"
        "phase fixed_tick:\n"
        "    from:\n"
        "        frame\n"
        "    every: 1s / 60\n"
        "    max: 8\n"
        "const:\n"
        "    GRACE = fixed_tick.delta * 6\n"
        "trait Timer:\n"
        "    var left: duration = 100ms\n"
        "entity Clock:\n"
        "    Timer\n"
        "rule Count:\n"
        "    each:\n"
        "        Timer as t\n"
        "    on fixed_tick as step:\n"
        "        t.left -= step.delta\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("generated_inject_external_event(::cactus_gen::frameEvent{.dt = dt, .delta = "
                        "cactus::duration_from_seconds(dt)});"));
    CHECK(code.contains("phase.delta = cactus::Duration{11760000};"));
    CHECK(code.contains("inline constexpr cactus::Duration fixed_tick_phase_delta{11760000};"));
    CHECK(code.contains("inline constexpr cactus::Duration GRACE = (::cactus_gen::detail::game::clock::fixed_tick_phase_delta * 6);"));
}

TEST_CASE("Codegen EnTT: graph scheduler state owns typed events phases commands and stable dispatch",
          "[codegen-entt][phase-runtime][5.1]") {
    ProgramNode program;
    const auto decorated = full_pipeline(
        "module game.scheduler\n"
        "pub extern event frame:\n"
        "    dt: float\n"
        "event Contact:\n"
        "    amount: int\n"
        "trait Marker:\n"
        "    var value: int\n"
        "phase input:\n"
        "    from:\n"
        "        frame\n"
        "    dt: float = frame.dt\n"
        "phase fixed_tick:\n"
        "    after:\n"
        "        input\n"
        "    every: 0.5\n"
        "    max: 2\n"
        "rule First:\n"
        "    on input:\n"
        "        let sample = input.dt\n"
        "rule Second:\n"
        "    each:\n"
        "        Marker\n"
        "    on input:\n"
        "        value = value + 1\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);

    CHECK(code.contains("#include <deque>"));
    CHECK(code.contains("#include <functional>"));
    CHECK(code.contains("#include <variant>"));
    CHECK(code.contains("using EventOccurrence = std::variant<::cactus_gen::ContactEvent, ::cactus_gen::frameEvent>;"));
    CHECK(code.contains("void generated_inject_external_event(::cactus_gen::frameEvent occurrence)"));
    CHECK(!code.contains("void generated_inject_external_event(ContactEvent occurrence)"));

    // QueuedEvent<Occurrence>/ActivationRuntime<Occurrence> are runtime-hosted
    // (backends/cpp-entt/runtime.hpp, covered directly by
    // test_runtime_activation_scheduler.cpp) — codegen only instantiates
    // ActivationRuntime<EventOccurrence> as SchedulerState's activation field,
    // it doesn't redefine either struct's body inline.
    CHECK(!code.contains("struct QueuedEvent"));
    CHECK(!code.contains("struct ActivationRuntime"));
    CHECK(!code.contains("enum class Kind : std::uint8_t { Spawn, Destroy, Add, Remove };"));
    CHECK(code.contains("ActivationRuntime<EventOccurrence> activation;"));

    CHECK(code.contains("namespace cactus_gen::game::scheduler {\nstruct InputPhase {"));
    CHECK(code.contains("namespace cactus_gen::game::scheduler {\nstruct FixedTickPhase {"));
    CHECK(code.contains("double accumulator{};"));
    CHECK(code.contains("double alpha{};"));
    CHECK(code.contains("std::uint64_t completed_batches{};"));
    CHECK(code.contains("float dt{};"));
    CHECK(
        code.contains("std::tuple<::cactus_gen::game::scheduler::InputPhase, "
                      "::cactus_gen::game::scheduler::FixedTickPhase> phases;"));

    const auto input_batch = code.find("std::type_identity<::cactus_gen::game::scheduler::InputPhase> tag) {");
    const auto fixed_batch = code.find("std::type_identity<::cactus_gen::game::scheduler::FixedTickPhase> tag) {");
    REQUIRE(input_batch != std::string::npos);
    REQUIRE(fixed_batch != std::string::npos);
    CHECK(input_batch < fixed_batch);
    CHECK(code.contains("constexpr double rate = 1.0;"));
    CHECK(code.contains(
        "const auto step = cactus::runtime::begin_cadence(phase.accumulator, root_event.dt, rate, interval, 2);"));
    CHECK(code.contains("repetition < step.repetitions;"));
    CHECK(code.contains("phase.dt = static_cast<float>(interval);"));
    CHECK(code.contains("cactus::runtime::end_cadence(phase.accumulator, phase.alpha, step.due, interval);"));
    CHECK(code.contains("++phase.completed_batches;"));

    const auto root_dispatch =
        code.find("void generated_process_root_event(entt::registry& registry, const ::cactus_gen::frameEvent&");
    REQUIRE(root_dispatch != std::string::npos);
    const auto input_call = code.find(
        "generated_run_phase_batch(registry, root_event, "
        "std::type_identity<::cactus_gen::game::scheduler::InputPhase>{});",
        root_dispatch);
    const auto fixed_call = code.find(
        "generated_run_phase_batch(registry, root_event, "
        "std::type_identity<::cactus_gen::game::scheduler::FixedTickPhase>{});",
        root_dispatch);
    REQUIRE(input_call != std::string::npos);
    REQUIRE(fixed_call != std::string::npos);
    CHECK(input_call < fixed_call);
    CHECK(code.contains("void generated_drain_external_events(entt::registry& registry)"));

    // reset_consumed_input() fires once per frame occurrence, before any phase
    // batch runs, regardless of the module's own phase-name choices.
    const auto reset_call = code.find("reset_consumed_input();", root_dispatch);
    REQUIRE(reset_call != std::string::npos);
    CHECK(reset_call < input_call);
    // This module declares phases named "input"/"fixed_tick" but none named
    // "render", so the graph-driven scheduler section (everything before the
    // always-emitted legacy generated_update_project/generated_render_project,
    // which unconditionally call these regardless of graph-driven usage) must
    // not contain the render-flush boundary or projected-trait cleanup.
    const auto legacy_start = code.find("void generated_update_project");
    REQUIRE(legacy_start != std::string::npos);
    const auto graph_driven_code = code.substr(0, legacy_start);
    CHECK(!graph_driven_code.contains("generated_begin_render();"));
    CHECK(!graph_driven_code.contains("generated_end_render();"));

    const auto main_start = code.find("int main()");
    const auto main_end   = code.find("#endif  // CACTUS_GENERATED_NO_MAIN", main_start);
    REQUIRE(main_start != std::string::npos);
    REQUIRE(main_end != std::string::npos);
    const auto main = code.substr(main_start, main_end - main_start);
    CHECK(main.contains("const float dt = cactus::runtime::clean_frame_dt(GetFrameTime());"));
    CHECK(main.contains("generated_inject_external_event(::cactus_gen::frameEvent{.dt = dt});"));
    CHECK(main.contains("generated_drain_external_events(registry);"));
    CHECK(!main.contains("generated_update_project"));
    CHECK(!main.contains("generated_render_project"));
    CHECK(main.find("generated_inject_external_event(frameEvent{.dt = dt});") ==
          main.rfind("generated_inject_external_event(frameEvent{.dt = dt});"));
    CHECK(code.contains("#ifndef CACTUS_GENERATED_NO_MAIN"));

    const auto first_dispatch  = code.find("{.canonical_id = \"game.scheduler.First/on game.scheduler.input\", .selectionless = true}");
    const auto second_dispatch = code.find("{.canonical_id = \"game.scheduler.Second/on game.scheduler.input\", .selectionless = false}");
    REQUIRE(first_dispatch != std::string::npos);
    REQUIRE(second_dispatch != std::string::npos);
    CHECK(first_dispatch < second_dispatch);

    const auto first_handler = code.find(
        "void first_on(entt::registry& registry, const "
        "::cactus_gen::game::scheduler::InputPhase& input,");
    const auto second_handler = code.find(
        "void second_on(entt::registry& registry, const "
        "::cactus_gen::game::scheduler::InputPhase& input,");
    REQUIRE(first_handler != std::string::npos);
    REQUIRE(second_handler != std::string::npos);
    CHECK(code.find("(void)registry;", first_handler) < code.find("}\n\n", first_handler));
    CHECK(code.find("registry.storage<entt::entity>()", first_handler) > code.find("}\n\n", first_handler));
    CHECK(code.find("registry.view<::cactus_gen::Marker>()", second_handler) < code.find("}\n\n", second_handler));

    const auto phase_dispatch = code.find(
        "void generated_dispatch_phase(entt::registry& registry, const "
        "::cactus_gen::game::scheduler::InputPhase& phase)");
    REQUIRE(phase_dispatch != std::string::npos);
    const auto first_call  = code.find("::cactus_gen::detail::first_on(registry, phase);", phase_dispatch);
    const auto second_call = code.find("::cactus_gen::detail::second_on(registry, phase);", phase_dispatch);
    REQUIRE(first_call != std::string::npos);
    REQUIRE(second_call != std::string::npos);
    CHECK(first_call < second_call);

    ProgramNode legacy_program;
    const auto legacy = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "rule Legacy:\n"
        "    on tick:\n"
        "        let sample = tick.dt\n",
        legacy_program);
    const auto legacy_code = CppEnttCodegen::generate(legacy);
    CHECK(!legacy_code.contains("Graph Activation Runtime State"));
    CHECK(!legacy_code.contains("SchedulerState"));
    CHECK(!legacy_code.contains("#include <variant>"));
    const auto legacy_main_start = legacy_code.find("int main()");
    const auto legacy_main_end   = legacy_code.find("#endif  // CACTUS_GENERATED_NO_MAIN", legacy_main_start);
    REQUIRE(legacy_main_start != std::string::npos);
    REQUIRE(legacy_main_end != std::string::npos);
    const auto legacy_main = legacy_code.substr(legacy_main_start, legacy_main_end - legacy_main_start);
    CHECK(legacy_main.contains("generated_update_project(registry, dispatcher, dt);"));
    CHECK(legacy_main.contains("generated_render_project(registry, dispatcher);"));
    const auto legacy_update = generated_function(legacy_code, "void generated_update_project");
    CHECK(!legacy_update.contains("legacy_tick"));
    CHECK(!legacy_code.contains("struct TickEvent"));
}

TEST_CASE("Codegen EnTT: declared phase fields are assigned from their resolved binding",
          "[codegen-entt][phase-runtime][phase-field-initializer]") {
    ProgramNode program;
    const auto decorated = full_pipeline(
        "module game.propagation\n"
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "    dt: float = frame.dt\n"
        "phase fixed_tick:\n"
        "    after:\n"
        "        tick\n"
        "    every: 0.1\n"
        "phase render:\n"
        "    after:\n"
        "        fixed_tick\n"
        "    alpha: float = fixed_tick.alpha\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);

    // Root-event-bound field: `tick.dt` is assigned from the batch's own `root_event` parameter.
    const auto tick_batch = code.find("std::type_identity<::cactus_gen::game::propagation::TickPhase> tag) {");
    REQUIRE(tick_batch != std::string::npos);
    const auto tick_dispatch = code.find("generated_dispatch_phase(registry, phase);", tick_batch);
    REQUIRE(tick_dispatch != std::string::npos);
    const auto tick_assignment = code.find("phase.dt = static_cast<float>(root_event.dt);", tick_batch);
    REQUIRE(tick_assignment != std::string::npos);
    CHECK(tick_assignment < tick_dispatch);

    const auto fixed_batch_decl = code.find("std::type_identity<::cactus_gen::game::propagation::FixedTickPhase> tag) {");
    REQUIRE(fixed_batch_decl != std::string::npos);
    REQUIRE(tick_batch < fixed_batch_decl);
    const auto tick_batch_body = code.substr(tick_batch, fixed_batch_decl - tick_batch);
    // A field is read from root_event, so the batch no longer needs to silence an unused parameter.
    CHECK(!tick_batch_body.contains("(void)root_event;"));

    // Upstream-phase-bound field: `render.alpha` is assigned from `fixed_tick`'s own persisted runtime state.
    const auto render_batch = code.find("std::type_identity<::cactus_gen::game::propagation::RenderPhase> tag) {");
    REQUIRE(render_batch != std::string::npos);
    const auto render_dispatch = code.find("generated_dispatch_phase(registry, phase);", render_batch);
    REQUIRE(render_dispatch != std::string::npos);
    const auto render_assignment = code.find(
        "phase.alpha = "
        "static_cast<float>(std::get<::cactus_gen::game::propagation::FixedTickPhase>(scheduler.phases).alpha);",
        render_batch);
    REQUIRE(render_assignment != std::string::npos);
    CHECK(render_assignment < render_dispatch);

    // The periodic phase's own synthesized dt/alpha bookkeeping is unaffected.
    REQUIRE(fixed_batch_decl < render_batch);
    const auto fixed_batch_body = code.substr(fixed_batch_decl, render_batch - fixed_batch_decl);
    CHECK(fixed_batch_body.contains("phase.dt = static_cast<float>(interval);"));
    CHECK(fixed_batch_body.contains("cactus::runtime::end_cadence(phase.accumulator, phase.alpha, step.due, interval);"));
    CHECK(!fixed_batch_body.contains("phase.dt = static_cast<float>(root_event.dt);"));

    // This module never declares phases named input/fixed_tick/tick/late_tick — its
    // pipeline is tick -> fixed_tick -> render, from a non-std.core module. The
    // render-flush boundary must still land on the phase literally named "render"
    // (module-agnostic), bracketing only its dispatch call.
    const auto render_begin_flush = code.find("generated_begin_render();", render_batch);
    const auto render_end_flush   = code.find("generated_end_render();", render_batch);
    REQUIRE(render_begin_flush != std::string::npos);
    REQUIRE(render_end_flush != std::string::npos);
    CHECK(render_begin_flush < render_dispatch);
    CHECK(render_dispatch < render_end_flush);
    CHECK(!fixed_batch_body.contains("generated_begin_render();"));
    CHECK(!fixed_batch_body.contains("generated_end_render();"));
    const auto tick_batch_body_full = code.substr(tick_batch, fixed_batch_decl - tick_batch);
    CHECK(!tick_batch_body_full.contains("generated_begin_render();"));
    CHECK(!tick_batch_body_full.contains("generated_end_render();"));
}

TEST_CASE("Codegen EnTT: graph-driven render flush wires per-frame housekeeping in the correct order",
          "[codegen-entt][phase-runtime][render-flush]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module game.flush\n"
        "pub extern event frame:\n"
        "    dt: float\n"
        "trait WorldTransform:\n"
        "    var position: vec2\n"
        "trait Renderer:\n"
        "    let texture: texture_id\n"
        "phase input:\n"
        "    from:\n"
        "        frame\n"
        "phase render:\n"
        "    after:\n"
        "        input\n"
        "extern rule SpriteRenderer:\n"
        "    each:\n"
        "        WorldTransform\n"
        "        Renderer\n"
        "    on render:\n"
        "        reads:\n"
        "            WorldTransform\n"
        "            Renderer\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);

    // reset_consumed_input() fires before the input phase batch, within the
    // frame-typed root-event handler; no projection is cleared at the frame's end.
    const auto root_event_fn = code.find(
        "void generated_process_root_event(entt::registry& registry, const ::cactus_gen::frameEvent& root_event,");
    REQUIRE(root_event_fn != std::string::npos);
    const auto reset_call = code.find("reset_consumed_input();", root_event_fn);
    const auto input_call = code.find(
        "generated_run_phase_batch(registry, root_event, std::type_identity<::cactus_gen::game::flush::InputPhase>{});",
        root_event_fn);
    const auto render_call = code.find(
        "generated_run_phase_batch(registry, root_event, "
        "std::type_identity<::cactus_gen::game::flush::RenderPhase>{});",
        root_event_fn);
    REQUIRE(reset_call != std::string::npos);
    REQUIRE(input_call != std::string::npos);
    REQUIRE(render_call != std::string::npos);
    CHECK(reset_call < input_call);
    CHECK(input_call < render_call);

    // generated_begin_render()/generated_end_render() bracket exactly the render
    // phase's dispatch call — not the event-cascade drain or activation commit.
    const auto render_batch = code.find("std::type_identity<::cactus_gen::game::flush::RenderPhase> tag) {");
    REQUIRE(render_batch != std::string::npos);
    const auto begin_flush   = code.find("generated_begin_render();", render_batch);
    const auto dispatch_call = code.find("generated_dispatch_phase(registry, phase);", render_batch);
    const auto end_flush     = code.find("generated_end_render();", render_batch);
    const auto cascade_drain = code.find("generated_drain_event_cascade(registry);", render_batch);
    const auto commit        = code.find("generated_commit_activation(registry);", render_batch);
    REQUIRE(begin_flush != std::string::npos);
    REQUIRE(dispatch_call != std::string::npos);
    REQUIRE(end_flush != std::string::npos);
    REQUIRE(cascade_drain != std::string::npos);
    REQUIRE(commit != std::string::npos);
    CHECK(begin_flush < dispatch_call);
    CHECK(dispatch_call < end_flush);
    CHECK(end_flush < cascade_drain);
    CHECK(cascade_drain < commit);

    // The input phase batch is untouched by the render-flush wrap.
    const auto input_batch = generated_function(code, "std::type_identity<::cactus_gen::game::flush::InputPhase> tag) {");
    CHECK(!input_batch.contains("generated_begin_render();"));
    CHECK(!input_batch.contains("generated_end_render();"));
}

TEST_CASE("Codegen EnTT: phase activations drain stable bounded event cascades",
          "[codegen-entt][phase-runtime][event-cascade][5.4]") {
    ProgramNode program;
    const auto decorated = full_pipeline(
        "module game.cascade\n"
        "pub extern event frame:\n"
        "    dt: float\n"
        "event Contact:\n"
        "    amount: int\n"
        "event Reaction:\n"
        "    amount: int\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "rule Producer:\n"
        "    on tick:\n"
        "        emit Contact:\n"
        "            amount = 1\n"
        "rule FirstContact:\n"
        "    on Contact:\n"
        "        emit Reaction:\n"
        "            amount = Contact.amount\n"
        "rule SecondContact:\n"
        "    on Contact:\n"
        "        let sample = Contact.amount\n"
        "rule ReactionConsumer:\n"
        "    on Reaction:\n"
        "        let sample = Reaction.amount\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    // Queueing is runtime-hosted (emit_event, backends/cpp-entt/runtime.hpp,
    // covered directly by test_runtime_activation_scheduler.cpp); codegen
    // only declares SchedulerState's ActivationRuntime<EventOccurrence> field
    // and routes handler-emitted events through the runtime helper by call name.
    CHECK(code.contains("ActivationRuntime<EventOccurrence> activation;"));
    CHECK(code.contains("generated_emit_event(::cactus_gen::ContactEvent{.amount = 1});"));
    CHECK(!code.contains("Contact.amount"));
    const auto first_contact = generated_function(code, "void first_contact_on(");
    CHECK(first_contact.contains("generated_emit_event(::cactus_gen::ReactionEvent{.amount = " +
                                 handler_payload_param(first_contact) + ".amount});"));
    CHECK(code.contains("generated_drain_event_cascade(registry);"));
    CHECK(code.contains("generated_dispatch_event(reg, occurrence, target);"));

    const auto contact_dispatch = code.find(
        "void generated_dispatch_event(entt::registry& registry, const ::cactus_gen::ContactEvent& occurrence,");
    REQUIRE(contact_dispatch != std::string::npos);
    const auto first_call =
        code.find("::cactus_gen::detail::first_contact_on(registry, occurrence, target);", contact_dispatch);
    const auto second_call =
        code.find("::cactus_gen::detail::second_contact_on(registry, occurrence, target);", contact_dispatch);
    REQUIRE(first_call != std::string::npos);
    REQUIRE(second_call != std::string::npos);
    CHECK(first_call < second_call);
}

TEST_CASE("Codegen EnTT: trigger-name reads lower to the handler payload parameter",
          "[codegen-entt][events][trigger-name]") {
    ProgramNode program;
    const auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "event Turn:\n"
        "    amount: int\n"
        "trait Holder:\n"
        "    var amount: int\n"
        "    var elapsed: float\n"
        "rule ReadFiltered:\n"
        "    each:\n"
        "        Holder as h\n"
        "    on Turn:\n"
        "        h.amount = Turn.amount\n"
        "rule ReadSelectionless:\n"
        "    on Turn:\n"
        "        let sample = Turn.amount + 1\n"
        "rule ReadAliased:\n"
        "    each:\n"
        "        Holder as h\n"
        "    after:\n"
        "        ReadFiltered\n"
        "    on Turn as t:\n"
        "        h.amount = t.amount + Turn.amount\n"
        "rule ReadTick:\n"
        "    each:\n"
        "        Holder as h\n"
        "    on tick:\n"
        "        h.elapsed = h.elapsed + tick.dt\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(!code.contains("Turn.amount"));

    const auto filtered = generated_function(code, "void read_filtered_on(");
    CHECK(filtered.contains("h.amount = " + handler_payload_param(filtered) + ".amount;"));

    const auto selectionless = generated_function(code, "void read_selectionless_on(");
    CHECK(selectionless.contains("cactus::num::add(" + handler_payload_param(selectionless) + ".amount, 1)"));

    const auto aliased = generated_function(code, "void read_aliased_on(");
    CHECK(handler_payload_param(aliased) == "t");
    CHECK(aliased.contains("h.amount = cactus::num::add(t.amount, t.amount);"));

    const auto tick = generated_function(code, "void read_tick_on(");
    CHECK(handler_payload_param(tick) == "tick");
    CHECK(tick.contains("h.elapsed = (h.elapsed + tick.dt);"));
}

TEST_CASE("Codegen EnTT: a module-qualified trigger name lowers to the handler payload parameter",
          "[codegen-entt][events][trigger-name]") {
    ImportedSymbols combat;
    combat.module_name         = "game.combat";
    combat.event_symbols["Hit"] = ImportedEvent{
        .name   = "Hit",
        .fields = {ResolvedField{.name = "amount", .type = {.kind = TypeKind::Int, .name = "int"}}},
    };
    ModuleImports imports;
    imports.add("combat", std::move(combat));

    ProgramNode program;
    const auto decorated = full_pipeline(
        "use game.combat as combat\n"
        "trait Holder:\n"
        "    var amount: int\n"
        "rule ReadQualified:\n"
        "    each:\n"
        "        Holder as h\n"
        "    on combat.Hit:\n"
        "        h.amount = combat.Hit.amount\n",
        program,
        imports);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(!code.contains("combat.Hit"));
    const auto handler = generated_function(code, "void read_qualified_");
    CHECK(handler.contains("h.amount = " + handler_payload_param(handler) + ".amount;"));
}

TEST_CASE("Codegen EnTT: a pair handler reads its trigger name through the payload parameter",
          "[codegen-entt][events][trigger-name][pair-relations]") {
    ProgramNode program;
    const auto decorated = full_pipeline(
        "event Turn:\n"
        "    amount: int\n"
        "trait Transform:\n"
        "    var x: float\n"
        "trait Solid\n"
        "event Contact:\n"
        "    other: entity_id\n"
        "rule PairRead:\n"
        "    pairs:\n"
        "        body:\n"
        "            Transform\n"
        "        wall:\n"
        "            Solid\n"
        "    on Turn:\n"
        "        if Turn.amount > 0:\n"
        "            emit Contact:\n"
        "                other = wall\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(!code.contains("Turn.amount"));
    const auto handler = generated_function(code, "void pair_read_on(");
    CHECK(handler.contains(handler_payload_param(handler) + ".amount > 0"));
}

TEST_CASE("Codegen EnTT: graph structural commands commit after cascades and between fixed repetitions",
          "[codegen-entt][phase-runtime][commands][5.5][5.6]") {
    ProgramNode program;
    const auto decorated = full_pipeline(
        "module game.commands\n"
        "pub extern event frame:\n"
        "    dt: float\n"
        "event Contact:\n"
        "    victim: entity_id\n"
        "trait Position:\n"
        "    var x: float\n"
        "trait Active\n"
        "template Particle:\n"
        "    Position:\n"
        "        x = 0.0\n"
        "phase fixed_tick:\n"
        "    from:\n"
        "        frame\n"
        "    every: 0.5\n"
        "    max: 2\n"
        "rule Producer:\n"
        "    each:\n"
        "        Position\n"
        "    on fixed_tick:\n"
        "        let particle = spawn Particle:\n"
        "            Position:\n"
        "                x = 1.0\n"
        "        add Active to particle\n"
        "        remove Active from self\n"
        "        emit Contact:\n"
        "            victim = self\n"
        "rule ContactConsumer:\n"
        "    on Contact:\n"
        "        destroy Contact.victim\n",
        program);

    const auto code         = CppEnttCodegen::generate(decorated);
    const auto spawned_name = extract_temp_name(code, "cactus_gen_spawned_");
    REQUIRE_FALSE(spawned_name.empty());
    CHECK(code.contains("auto " + spawned_name +
                        " = cactus::runtime::entt_backend::generated_reserve_entity(registry);"));
    CHECK(code.contains("::cactus_gen::detail::create_particle_at(registry, " + spawned_name + ");"));
    CHECK(code.contains("generated_queue_structural_command("));
    CHECK(code.contains("StructuralCommand::Kind::Spawn"));
    CHECK(code.contains("StructuralCommand::Kind::Add"));
    CHECK(code.contains("StructuralCommand::Kind::Remove"));
    CHECK(code.contains("StructuralCommand::Kind::Destroy"));

    const auto fixed_batch = code.find("std::type_identity<::cactus_gen::game::commands::FixedTickPhase> tag) {");
    REQUIRE(fixed_batch != std::string::npos);
    const auto repetition =
        code.find("for (std::uint64_t repetition = 0; repetition < step.repetitions; ++repetition)", fixed_batch);
    const auto cascade  = code.find("generated_drain_event_cascade(registry);", repetition);
    const auto commit   = code.find("generated_commit_activation(registry);", repetition);
    const auto inactive = code.find("scheduler.activation.active = false;", repetition);
    REQUIRE(repetition != std::string::npos);
    REQUIRE(cascade != std::string::npos);
    REQUIRE(commit != std::string::npos);
    REQUIRE(inactive != std::string::npos);
    CHECK(cascade < commit);
    CHECK(commit < inactive);

    const auto commit_fn = code.find("void generated_commit_activation(entt::registry& registry)");
    REQUIRE(commit_fn != std::string::npos);
    // No lifecycle trigger here, so commit routes through the
    // runtime's commit_activation with no lifecycle trackers — applying
    // queued commands before draining is now a runtime-level invariant
    // (test_runtime_activation_scheduler.cpp), not per-program text.
    const auto commit_call =
        code.find("commit_activation(activation, registry, &generated_drain_event_cascade);", commit_fn);
    REQUIRE(commit_call != std::string::npos);

    ProgramNode legacy_program;
    const auto legacy = full_pipeline(
        "trait Position:\n"
        "    var x: float\n"
        "template Particle:\n"
        "    Position:\n"
        "        x = 0.0\n"
        "event tick:\n"
        "    dt: float\n"
        "rule LegacySpawner:\n"
        "    on tick:\n"
        "        let particle = spawn Particle:\n"
        "            Position:\n"
        "                x = 1.0\n",
        legacy_program);
    const auto legacy_code         = CppEnttCodegen::generate(legacy);
    const auto legacy_spawned_name = extract_temp_name(legacy_code, "cactus_gen_spawned_");
    REQUIRE_FALSE(legacy_spawned_name.empty());
    CHECK(legacy_code.contains("auto " + legacy_spawned_name + " = ::cactus_gen::detail::create_particle(registry);"));
    CHECK(!legacy_code.contains("generated_reserve_entity"));
    CHECK(!legacy_code.contains("generated_queue_structural_command"));
}

TEST_CASE("Codegen EnTT: set queues a durable-value patch without projection cancel or baseline retain",
          "[codegen-entt][phase-runtime][commands][deferred-set]") {
    ProgramNode program;
    const auto decorated = full_pipeline("module game.patch\n"
                                         "pub extern event frame:\n"
                                         "    dt: float\n"
                                         "trait Health:\n"
                                         "    var current: int = 10\n"
                                         "    var max: int = 10\n"
                                         "trait Aim:\n"
                                         "    var other: entity_id\n"
                                         "phase tick:\n"
                                         "    from:\n"
                                         "        frame\n"
                                         "rule Patch:\n"
                                         "    each:\n"
                                         "        Aim as aim\n"
                                         "    on tick:\n"
                                         "        set Health on aim.other:\n"
                                         "            current = 1\n",
                                         program);

    const auto code  = CppEnttCodegen::generate(decorated);
    const auto start = code.find("StructuralCommand::Kind::Set");
    REQUIRE(start != std::string::npos);
    const auto end = code.find("});", start);
    REQUIRE(end != std::string::npos);
    const auto command = code.substr(start, end - start);

    CHECK(command.contains("registry.try_get<::cactus_gen::Health>("));
    CHECK(command.contains("->current = "));
    CHECK(!command.contains("max"));
    CHECK(!command.contains("retain_construction"));
    CHECK(!command.contains("emplace"));
}

TEST_CASE("Codegen EnTT: compiler-owned contracted effects execute only through stable graph dispatch",
          "[codegen-entt][external-handler][effects][6.4]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.render.meshes\n"
        "pub extern event frame:\n"
        "    dt: float\n"
        "trait WorldTransform:\n"
        "    var position: vec3\n"
        "    var rotation: quat\n"
        "    var scale: vec3\n"
        "trait Renderer:\n"
        "    let mesh: mesh_id\n"
        "    let material: material_id\n"
        "    var visible: bool\n"
        "    var cast_shadow: bool\n"
        "    var color: color\n"
        "trait DirectionalLight:\n"
        "    var direction: vec3\n"
        "    var color: color\n"
        "    var enabled: bool\n"
        "phase render:\n"
        "    from:\n"
        "        frame\n"
        "extern rule MeshRenderer:\n"
        "    each:\n"
        "        WorldTransform\n"
        "        Renderer\n"
        "    on render:\n"
        "        reads:\n"
        "            WorldTransform\n"
        "            Renderer\n"
        "        effects:\n"
        "            graphics\n"
        "extern rule DirectionalLightRender:\n"
        "    each:\n"
        "        DirectionalLight\n"
        "    after:\n"
        "        MeshRenderer\n"
        "    on render:\n"
        "        reads:\n"
        "            DirectionalLight\n"
        "        effects:\n"
        "            graphics\n",
        program);

    for (auto& declaration : program.declarations) {
        if (auto* rule = std::get_if<ExternRuleNode>(&declaration)) {
            rule->is_stdlib = true;
        }
    }

    const auto code = CppEnttCodegen::generate(decorated);
    const auto dispatch = generated_function(code,
                                             "void generated_dispatch_phase(entt::registry& registry, const "
                                             "::cactus_gen::stdlib::render::meshes::RenderPhase& phase)");
    const std::string mesh_call  = "::cactus_gen::detail::stdlib::render::meshes::mesh_renderer_tick(registry);";
    const std::string light_call = "::cactus_gen::detail::stdlib::render::meshes::directional_light_render_tick(registry);";
    const auto first             = dispatch.find(mesh_call);
    const auto second            = dispatch.find(light_call);
    REQUIRE(first != std::string::npos);
    REQUIRE(second != std::string::npos);
    CHECK(first < second);
    // Phase-dispatch call dedup only collapses genuine same-symbol
    // collisions — two distinct nodes that resolve to two different
    // underlying functions in the same phase batch still each get exactly
    // one call.
    CHECK(count_occurrences(without_linearization_harness(dispatch), mesh_call) == 1);
    CHECK(count_occurrences(without_linearization_harness(dispatch), light_call) == 1);

    CHECK(!code.contains("cactus_external__std_render_meshes__MeshRenderer"));
    CHECK(!code.contains("cactus_external__std_render_meshes__DirectionalLightRender"));
    const auto update = generated_function(code, "void generated_update_project(");
    const auto render = generated_function(code, "void generated_render_project(");
    CHECK(!update.contains("mesh_renderer_tick"));
    CHECK(!update.contains("directional_light_render_tick"));
    CHECK(!render.contains("mesh_renderer_tick"));
    CHECK(!render.contains("directional_light_render_tick"));
}

TEST_CASE(
    "Codegen EnTT: phase-dispatch call emission calls each distinct implementation function once",
    "[codegen-entt][phase-runtime][mixed-module-extern-rules]") {
    // std.editor imports both transform modules, so one late_tick batch holds two
    // TransformPropagation nodes with the same short name. A clone of the flat node with
    // its identity moved to std.transform.volume stands in for the linker's merge.
    ProgramNode program;
    auto decorated = full_pipeline(
        "module std.transform.flat\n"
        "pub extern event frame:\n"
        "    dt: float\n"
        "trait Parent:\n"
        "    var parent: entity_id\n"
        "trait LocalTransform:\n"
        "    var position: vec2\n"
        "    var rotation: float\n"
        "    var scale: vec2\n"
        "trait WorldTransform:\n"
        "    var position: vec2\n"
        "    var rotation: float\n"
        "    var scale: vec2\n"
        "phase late_tick:\n"
        "    from:\n"
        "        frame\n"
        "extern rule TransformPropagation:\n"
        "    each:\n"
        "        Parent\n"
        "        LocalTransform\n"
        "        WorldTransform\n"
        "    on late_tick:\n"
        "        reads:\n"
        "            Parent\n"
        "            LocalTransform\n"
        "        writes:\n"
        "            WorldTransform\n",
        program);

    ExternRuleNode* flat_rule = nullptr;
    for (auto& declaration : program.declarations) {
        if (auto* rule = std::get_if<ExternRuleNode>(&declaration)) {
            rule->is_stdlib = true;
            flat_rule       = rule;
        }
    }
    REQUIRE(flat_rule != nullptr);
    REQUIRE(flat_rule->resolved_rule_id.has_value());

    auto flat_node_it = std::ranges::find_if(decorated.execution_graph.handlers, [&](const auto& node) {
        return node.identity.rule == *flat_rule->resolved_rule_id;
    });
    REQUIRE(flat_node_it != decorated.execution_graph.handlers.end());

    // ExternRuleNode is move-only (order_by's SortKey holds a
    // std::unique_ptr<ExprNode>), and flat_rule must stay intact for its own
    // dispatch below, so clone field-by-field instead of copy-constructing;
    // this fixture never sets order by:, so leaving it default-empty matches
    // flat_rule's own state exactly.
    ExternRuleNode volume_rule;
    volume_rule.name                   = flat_rule->name;
    volume_rule.is_stdlib               = flat_rule->is_stdlib;
    volume_rule.resolved_rule_id        = flat_rule->resolved_rule_id;
    volume_rule.resolved_after_rule_ids = flat_rule->resolved_after_rule_ids;
    volume_rule.filter                  = flat_rule->filter;
    volume_rule.exclude                 = flat_rule->exclude;
    volume_rule.after_rules             = flat_rule->after_rules;
    volume_rule.handlers                = flat_rule->handlers;
    volume_rule.location                = flat_rule->location;
    volume_rule.resolved_rule_id->module.name = "std.transform.volume";
    const auto volume_rule_id                 = *volume_rule.resolved_rule_id;
    program.declarations.emplace_back(std::move(volume_rule));

    const auto flat_identity  = flat_node_it->identity;
    HandlerNode volume_node   = *flat_node_it;
    volume_node.identity.rule = volume_rule_id;
    decorated.execution_graph.handlers.push_back(volume_node);
    decorated.execution_graph.stable_topological_order.push_back(volume_node.identity);
    // A repeated node resolves to the same function as its first entry.
    decorated.execution_graph.stable_topological_order.push_back(flat_identity);

    decorated.module_name = "waving_label_test";

    const auto code = CppEnttCodegen::generate(decorated);
    const auto dispatch = without_linearization_harness(
        generated_function(code,
                           "void generated_dispatch_phase(entt::registry& registry, "
                           "const ::cactus_gen::stdlib::transform::flat::LateTickPhase& phase)"));
    CHECK(count_occurrences(dispatch, "transform_propagation_tick(registry);") == 2);
    CHECK(count_occurrences(
              dispatch, "::cactus_gen::detail::stdlib::transform::flat::transform_propagation_tick(registry);") == 1);
    CHECK(count_occurrences(
              dispatch, "::cactus_gen::detail::stdlib::transform::volume::transform_propagation_tick(registry);") == 1);
}

TEST_CASE("Codegen EnTT: the contract audit adds code only when asked", "[codegen-entt][contract-audit]") {
    ProgramNode program;
    auto decorated = full_pipeline("trait Health:\n"
                                   "    var hp: int = 10\n"
                                   "    var regen: int = 1\n"
                                   "    var healed: int = 0\n"
                                   "trait Mark\n"
                                   "event Healed:\n"
                                   "    amount: int\n"
                                   "pub extern event Tick\n"
                                   "rule Heal:\n"
                                   "    each:\n"
                                   "        Health as h\n"
                                   "    on Tick:\n"
                                   "        h.hp = h.regen\n"
                                   "        h.healed += 1\n"
                                   "        add Mark\n"
                                   "        emit Healed:\n"
                                   "            amount = h.regen\n",
                                   program);
    const auto plain = CppEnttCodegen::generate(decorated);
    CHECK_FALSE(plain.contains("contract_audit"));
    CHECK_FALSE(plain.contains("audit_"));

    decorated.contract_audit = true;
    const auto audited = CppEnttCodegen::generate(decorated);
    CHECK(audited.contains("#include \"backends/cpp-entt/contract_audit.hpp\""));
    CHECK(audited.contains("contract_audit_trait_name<"));
    CHECK(audited.contains("ContractAuditHandlerScope cactus_audit_scope("));
    CHECK(audited.contains(".hp\", \"Assign\", \"test.cactus:14:9\")"));
    CHECK(audited.contains(".healed\", \"Accum\", \"test.cactus:15:9\")"));
    CHECK(audited.contains("audit_command(\"add "));
    CHECK(audited.contains("audit_emit(\""));
    CHECK(audited.contains("audit_read(\""));
    CHECK(audited.contains("contract.writes = {"));
}

// ── Pair relations (dsl-pair-relations, 5.5) ─────────────────────────────────

static const std::string& pair_codegen_traits() {
    static const std::string value =
        "trait DynamicBody:\n"
        "    var vx: float\n"
        "trait Transform:\n"
        "    var x: float\n"
        "trait Solid:\n"
        "    var active: bool = true\n"
        "trait Collider:\n"
        "    var mask: int\n"
        "event Contact:\n"
        "    other: entity_id\n";
    return value;
}

TEST_CASE("Codegen EnTT: pair handler snapshots both bindings and iterates their product",
          "[codegen-entt][pair-relations]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n" +
            pair_codegen_traits() +
            "rule DetectContacts:\n"
            "    pairs:\n"
            "        body:\n"
            "            DynamicBody\n"
            "            Transform\n"
            "        wall:\n"
            "            Solid\n"
            "            Collider\n"
            "    on tick:\n"
            "        if body != wall and body[Transform].x > 0.0 and wall[Collider].mask > 0:\n"
            "            emit Contact:\n"
            "                other = wall\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            // Two independent typed snapshots, not a materialized tuple list.
            CHECK(code.contains("const auto& body_snapshot = cactus::runtime::entt_backend::ordered_membership<"
                                "::cactus_gen::DynamicBody, ::cactus_gen::Transform>(registry);"));
            CHECK(code.contains("const auto& wall_snapshot = cactus::runtime::entt_backend::ordered_membership<"
                                "::cactus_gen::Solid, ::cactus_gen::Collider>(registry);"));
            // Left-binding-major nested iteration over the snapshots, in the
            // untargeted (broadcast) branch — the recipient-targeted branch
            // precedes it and has its own incident-tuple loop shapes.
            const auto broadcast_branch = code.find("} else {");
            REQUIRE(broadcast_branch != std::string::npos);
            const auto body_loop = code.find("for (auto body : body_snapshot)", broadcast_branch);
            const auto wall_loop = code.find("for (auto wall : wall_snapshot)", broadcast_branch);
            REQUIRE(body_loop != std::string::npos);
            REQUIRE(wall_loop != std::string::npos);
            CHECK(body_loop < wall_loop);
            // Recipient-targeted delivery: incident tuples only, tested via an
            // O(1) all_of<> membership check against the recipient.
            CHECK(code.contains("if (cactus_recipient.has_value()) {"));
            const auto recipient = extract_temp_name(code, "cactus_gen_recipient_");
            REQUIRE_FALSE(recipient.empty());
            CHECK(code.contains("const auto " + recipient + " = *cactus_recipient;"));
            CHECK(code.contains("if (registry.all_of<::cactus_gen::DynamicBody, ::cactus_gen::Transform>(" + recipient +
                                ")) {"));
            CHECK(code.contains("if (body == " + recipient + ") { continue; }"));
            // Pair-bound trait reads are const.
            CHECK(code.contains("registry.get<const ::cactus_gen::Transform>(body).x"));
            CHECK(code.contains("registry.get<const ::cactus_gen::Collider>(wall).mask"));
            // Bare binding identifiers used directly as entity_id (emit target).
            CHECK(code.contains("(body != wall)"));
        }
    }
}

TEST_CASE(
    "Codegen EnTT: pair handler wraps the tuple body in a single shared per-invocation lambda so "
    "`return` skips only the current tuple",
    "[codegen-entt][pair-relations]") {
    // Regression test: DetectBubbleContact in examples/bouncy-bubbles rejects
    // self-pairs with `if a == b: return`. Both bindings snapshot the same
    // entity set in the same order, so the very first tuple the broadcast
    // double loop produces is always a self-pair — if `return` were a bare
    // C++ `return;` spliced directly into the loop body (no lambda), it
    // would exit the whole generated handler function on that first tuple
    // and no other pair would ever be evaluated. dedupe-handler-dispatch-
    // codegen: the body lives in one named lambda, defined once ahead of
    // every dispatch branch, and each branch invokes it by name.
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n" +
            pair_codegen_traits() +
            "rule DetectBubbleContact:\n"
            "    pairs:\n"
            "        a:\n"
            "            Collider\n"
            "        b:\n"
            "            Collider\n"
            "    on tick:\n"
            "        if a == b:\n"
            "            return\n"
            "        emit Contact:\n"
            "            other = b\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code                 = EnttSystemEmitter::emit_system(*sys, decorated);
            const auto pair_body_name = extract_temp_name(code, "cactus_gen_pair_body_");
            REQUIRE_FALSE(pair_body_name.empty());

            const auto lambda_def = code.find("auto " + pair_body_name + " = [&]([[maybe_unused]] entt::entity a, [[maybe_unused]] entt::entity b) {");
            REQUIRE(lambda_def != std::string::npos);
            const auto return_stmt = code.find("return;", lambda_def);
            REQUIRE(return_stmt != std::string::npos);
            const auto recipient_branch = code.find("if (cactus_recipient.has_value()) {");
            REQUIRE(recipient_branch != std::string::npos);
            // The lambda (and the `return` inside it) is defined once, ahead
            // of every dispatch branch, so `return` ends only that call's
            // tuple instead of the enclosing generated function.
            CHECK(lambda_def < recipient_branch);
            CHECK(return_stmt < recipient_branch);

            const auto broadcast_branch = code.find("} else {", recipient_branch);
            REQUIRE(broadcast_branch != std::string::npos);
            const auto a_loop = code.find("for (auto a : a_snapshot)", broadcast_branch);
            const auto b_loop = code.find("for (auto b : b_snapshot)", broadcast_branch);
            REQUIRE(a_loop != std::string::npos);
            REQUIRE(b_loop != std::string::npos);
            CHECK(a_loop < b_loop);
            // The broadcast full scan dispatches into the shared lambda by call.
            const auto broadcast_call = code.find(pair_body_name + "(a, b);", b_loop);
            CHECK(broadcast_call != std::string::npos);
        }
    }
}

TEST_CASE(
    "Codegen EnTT: pair handler dispatches both recipient-targeted branches into the shared "
    "per-invocation lambda",
    "[codegen-entt][pair-relations]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n" +
            pair_codegen_traits() +
            "rule DetectBubbleContact:\n"
            "    pairs:\n"
            "        a:\n"
            "            Collider\n"
            "        b:\n"
            "            Collider\n"
            "    on tick:\n"
            "        if a == b:\n"
            "            return\n"
            "        emit Contact:\n"
            "            other = b\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code                 = EnttSystemEmitter::emit_system(*sys, decorated);
            const auto pair_body_name = extract_temp_name(code, "cactus_gen_pair_body_");
            REQUIRE_FALSE(pair_body_name.empty());
            const auto lambda_def = code.find("auto " + pair_body_name + " = [&]([[maybe_unused]] entt::entity a, [[maybe_unused]] entt::entity b) {");
            REQUIRE(lambda_def != std::string::npos);

            const auto recipient_branch = code.find("if (cactus_recipient.has_value()) {");
            REQUIRE(recipient_branch != std::string::npos);
            CHECK(lambda_def < recipient_branch);
            const auto broadcast_branch = code.find("} else {", recipient_branch);
            REQUIRE(broadcast_branch != std::string::npos);

            // Recipient-as-left: `a` fixed to the target, looping over `b`,
            // dispatching into the shared lambda by call.
            const auto left_loop = code.find("for (auto b : b_snapshot)", recipient_branch);
            REQUIRE(left_loop != std::string::npos);
            CHECK(left_loop < broadcast_branch);
            const auto left_call = code.find(pair_body_name + "(a, b);", left_loop);
            REQUIRE(left_call != std::string::npos);
            CHECK(left_call < broadcast_branch);

            // Recipient-as-right: `b` fixed to the target, looping over `a`,
            // dispatching into the shared lambda by call.
            const auto right_loop = code.find("for (auto a : a_snapshot)", left_call);
            REQUIRE(right_loop != std::string::npos);
            CHECK(right_loop < broadcast_branch);
            const auto right_call = code.find(pair_body_name + "(a, b);", right_loop);
            REQUIRE(right_call != std::string::npos);
            CHECK(right_call < broadcast_branch);
        }
    }
}

TEST_CASE("Codegen EnTT: pair handler body text appears exactly once across all three dispatch sites",
          "[codegen-entt][pair-relations]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n" +
            pair_codegen_traits() +
            "rule DetectBubbleContact:\n"
            "    pairs:\n"
            "        a:\n"
            "            Collider\n"
            "        b:\n"
            "            Collider\n"
            "    on tick:\n"
            "        if a == b:\n"
            "            return\n"
            "        emit Contact:\n"
            "            other = b\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            // Recipient-as-left, recipient-as-right, and the broadcast full
            // scan all dispatch into one shared lambda, so the body's
            // distinguishing `return;` statement is text-present exactly
            // once in the generated function rather than once per site.
            CHECK(count_occurrences(code, "return;") == 1);
        }
    }
}

TEST_CASE("Codegen EnTT: pair binding selecting the same trait as the other binding gets distinct access",
          "[codegen-entt][pair-relations]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n" +
            pair_codegen_traits() +
            "rule DetectContacts:\n"
            "    pairs:\n"
            "        body:\n"
            "            Collider\n"
            "        wall:\n"
            "            Collider\n"
            "    on tick:\n"
            "        if body[Collider].mask > wall[Collider].mask:\n"
            "            emit Contact:\n"
            "                other = wall\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("registry.get<const ::cactus_gen::Collider>(body).mask"));
            CHECK(code.contains("registry.get<const ::cactus_gen::Collider>(wall).mask"));
        }
    }
}

TEST_CASE(
    "Codegen EnTT: pair binding-local alias shadowing another trait's name still resolves to its own "
    "canonical trait, not the shadowed spelling",
    "[codegen-entt][pair-relations]") {
    // `wall` aliases `Solid` as `Collider`, deliberately colliding with the
    // real `Collider` trait's name. Codegen must consume the resolved
    // BoundTraitAccess identity attached by semantic analysis rather than
    // re-deriving the trait from the dotted source spelling — a naive
    // string-based resolver would mistake `wall.Collider.active` for the
    // unrelated `Collider` trait (which has no `active` field) instead of
    // `Solid` (which does).
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n" +
            pair_codegen_traits() +
            "rule DetectContacts:\n"
            "    pairs:\n"
            "        body:\n"
            "            DynamicBody\n"
            "        wall:\n"
            "            Solid as Collider\n"
            "    on tick:\n"
            "        if Collider.active:\n"
            "            emit Contact:\n"
            "                other = wall\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("registry.get<const ::cactus_gen::Solid>(wall).active"));
            CHECK(!code.contains("registry.get<const Collider>(wall)"));
        }
    }
}

TEST_CASE("Codegen EnTT: pair binding-local alias and qualified imported trait resolve to canonical access",
          "[codegen-entt][pair-relations]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n" +
            pair_codegen_traits() +
            "rule DetectContacts:\n"
            "    pairs:\n"
            "        body:\n"
            "            DynamicBody\n"
            "        wall:\n"
            "            Collider as c\n"
            "    on tick:\n"
            "        if c.mask > 0:\n"
            "            emit Contact:\n"
            "                other = wall\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("registry.get<const ::cactus_gen::Collider>(wall).mask"));
        }
    }
}

TEST_CASE("Codegen EnTT: pair handler under the graph runtime uses targeted emit and buffered project",
          "[codegen-entt][pair-relations][runtime-graph]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n" +
            pair_codegen_traits() +
            "trait GroundContact:\n"
            "    var active: bool = true\n"
            "rule DetectContacts:\n"
            "    pairs:\n"
            "        body:\n"
            "            DynamicBody\n"
            "        wall:\n"
            "            Solid\n"
            "    on tick:\n"
            "        emit Contact to body:\n"
            "            other = wall\n"
            "        project GroundContact to body\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    // CreationOrdinal is runtime-hosted (backends/cpp-entt/runtime.hpp);
    // codegen must not redefine it inline (duplicate-definition error, since
    // runtime.hpp is always included).
    CHECK(!code.contains("struct CreationOrdinal {"));
    // Targeted emit resolves `body` to the per-tuple loop variable, evaluates
    // it once, and carries it into the queued occurrence via the targeted
    // emit path (targeted-event-delivery) rather than a validity guard around
    // broadcast dispatch. The recipient temporary is mangled so it can never
    // collide with a `to:` expression that is itself the bare identifier
    // `target` (e.g. `emit X(to: target)`).
    const auto emit_target_name = extract_temp_name(code, "cactus_gen_emit_target_");
    REQUIRE_FALSE(emit_target_name.empty());
    CHECK(code.contains("const auto " + emit_target_name + " = body;"));
    CHECK(code.contains("if (registry.valid(" + emit_target_name + ")) {"));
    CHECK(code.contains("generated_emit_targeted_event(::cactus_gen::ContactEvent{.other = wall}, " + emit_target_name +
                        ");"));
    // Project remains an immediate (non-buffered) call, same as unary rules.
    CHECK(code.contains("::cactus::runtime::entt_backend::project_trait<::cactus_gen::GroundContact>(registry, body);"));
}

TEST_CASE("Codegen EnTT: pair binding on a marker (zero-field) trait still snapshots correctly",
          "[codegen-entt][pair-relations]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "trait DynamicBody:\n"
        "    var vx: float\n"
        "trait Solid\n"
        "event Contact:\n"
        "    other: entity_id\n"
        "rule DetectContacts:\n"
        "    pairs:\n"
        "        body:\n"
        "            DynamicBody\n"
        "        wall:\n"
        "            Solid\n"
        "    on tick:\n"
        "        emit Contact to body:\n"
        "            other = wall\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("wall_snapshot = cactus::runtime::entt_backend::ordered_membership<::cactus_gen::Solid>(registry);"));
            CHECK(code.contains("for (auto wall : wall_snapshot)"));
        }
    }
}

// ── Recipient-aware event runtime (targeted-event-delivery, 6.4) ────────────

TEST_CASE("Codegen EnTT: drain_event_cascade drops a stale-recipient occurrence before any dispatch",
          "[codegen-entt][targeted-event-delivery]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "event Contact:\n"
        "    other: entity_id\n"
        "rule Consumer:\n"
        "    on Contact:\n"
        "        let x = 1\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    // The stale-recipient guard ("checked once, before dispatch, drops the
    // occurrence for every consumer") is runtime-hosted (drain_event_cascade,
    // backends/cpp-entt/runtime.hpp) and covered directly by
    // test_runtime_activation_scheduler.cpp; this codegen-level test only
    // checks that generated_drain_event_cascade routes through it with a
    // dispatch lambda wrapping generated_dispatch_event.
    // A forward declaration of this function precedes its definition, so the
    // search must include the opening brace to skip past it.
    const auto drain = generated_function(code, "void generated_drain_event_cascade(entt::registry& registry) {");
    CHECK(drain.contains("drain_event_cascade("));
    CHECK(drain.contains("generated_scheduler_state().activation, registry,"));
    CHECK(drain.contains("generated_dispatch_event(reg, occurrence, target);"));
}

TEST_CASE("Codegen EnTT: a targeted emit forwards its recipient to the runtime",
          "[codegen-entt][targeted-event-delivery]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "event Contact:\n"
        "    other: entity_id\n"
        "rule Producer:\n"
        "    on tick:\n"
        "        emit Contact to Producer:\n"
        "            other = Producer\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    // The queued envelope keeps the recipient through any delay; that is
    // runtime-hosted and covered by test_runtime_activation_scheduler.cpp.
    const auto targeted =
        generated_function(code, "void generated_emit_targeted_event(Occurrence occurrence, entt::entity target)");
    CHECK(targeted.contains(
        "emit_targeted_event(generated_scheduler_state().activation, std::move(occurrence), target);"));
}

namespace {

const std::string kCycleFrame =
    "pub extern event frame:\n"
    "    dt: float\n"
    "phase fixed_tick:\n"
    "    from:\n"
    "        frame\n"
    "    every: 1.0 / 60.0\n"
    "phase tick:\n"
    "    after:\n"
    "        fixed_tick\n"
    "event Knock\n"
    "trait Door:\n"
    "    var knocks: int = 0\n"
    "entity Front:\n"
    "    Door\n"
    "rule Starter:\n"
    "    on fixed_tick:\n"
    "        emit Knock to Front\n";

const std::string kAnswerAndLogger =
    "rule Answer:\n"
    "    each:\n"
    "        Door as door\n"
    "    on Knock:\n"
    "        door.knocks = door.knocks + 1\n"
    "        emit Knock to self\n"
    "rule Logger:\n"
    "    on Knock:\n"
    "        let seen = 1\n"
    "rule Idle:\n"
    "    on tick:\n"
    "        let idle = 1\n";

}  // namespace

TEST_CASE("Codegen EnTT: an acyclic program generates no delay machinery", "[codegen-entt][delivery-cycles]") {
    ProgramNode program;
    auto decorated = full_pipeline(kCycleFrame +
                                       "rule Logger:\n"
                                       "    on Knock:\n"
                                       "        let seen = 1\n",
                                   program);

    const auto code = CppEnttCodegen::generate(decorated);
    CHECK_FALSE(code.contains("DelayedQueue"));
    CHECK_FALSE(code.contains("current_delayed"));
    CHECK_FALSE(code.contains("current_component"));
    CHECK_FALSE(code.contains("route_admits"));
    CHECK_FALSE(code.contains("deliver_delayed_events"));
}

TEST_CASE("Codegen EnTT: a cyclic program queues delays per producing phase and on the host clock",
          "[codegen-entt][delivery-cycles]") {
    ProgramNode program;
    auto decorated = full_pipeline(kCycleFrame + kAnswerAndLogger, program);

    const auto code  = CppEnttCodegen::generate(decorated);
    const auto state = generated_function(code, "struct SchedulerState {");
    CHECK(state.contains("DelayedQueue<EventOccurrence> delayed_host;"));
    CHECK(state.contains("std::tuple<PhaseDelayedQueue<::cactus_gen::test::FixedTickPhase>> delayed;"));
    CHECK_FALSE(state.contains("delayed_tick;"));

    const auto fixed = generated_function(code, "std::type_identity<::cactus_gen::test::FixedTickPhase> tag) {");
    CHECK(fixed.contains(
        "current_delayed = &std::get<PhaseDelayedQueue<::cactus_gen::test::FixedTickPhase>>(scheduler.delayed);"));
    const auto dispatch_at = fixed.find("generated_dispatch_phase(registry, phase);");
    const auto deliver_at  = fixed.find("deliver_delayed_events(scheduler.activation);");
    const auto drain_at    = fixed.find("generated_drain_event_cascade(registry);");
    REQUIRE(dispatch_at != std::string::npos);
    REQUIRE(deliver_at != std::string::npos);
    CHECK(dispatch_at < deliver_at);
    CHECK(deliver_at < drain_at);
    const auto idle = generated_function(code, "std::type_identity<::cactus_gen::test::TickPhase> tag) {");
    CHECK_FALSE(idle.contains("deliver_delayed_events"));

    const auto external = generated_function(code, "void generated_drain_external_events(entt::registry& registry) {");
    CHECK(external.contains("delayed_host"));
}

TEST_CASE("Codegen EnTT: emits and dispatch follow the routes the graph implies", "[codegen-entt][delivery-cycles]") {
    ProgramNode program;
    auto decorated = full_pipeline(kCycleFrame + kAnswerAndLogger, program);
    const auto code = CppEnttCodegen::generate(decorated);

    // Answer's Knock reaches Answer by delay and Logger now, so it splits.
    const auto targeted = generated_function(
        code, "void generated_emit_targeted_event(::cactus_gen::KnockEvent occurrence, entt::entity target) {");
    CHECK(targeted.contains("switch (activation.current_component) {"));
    CHECK(targeted.contains("DeliveryRoute::ImmediateOnly"));
    CHECK(targeted.contains("emit_delayed_targeted_event(activation, occurrence, target, DeliveryRoute::DelayedOnly"));
    CHECK(targeted.contains("emit_targeted_event(activation, occurrence, target);"));
    CHECK_FALSE(targeted.contains("std::move(occurrence)"));
    CHECK(targeted.contains("default:"));

    const auto dispatch = generated_function(
        code, "void generated_dispatch_event(entt::registry& registry, const ::cactus_gen::KnockEvent& occurrence");
    CHECK(dispatch.contains("route_admits(activation.delivery_route, activation.delivery_component, 0U)"));
    CHECK(dispatch.contains("route_admits(activation.delivery_route, activation.delivery_component, kNoComponent)"));
    CHECK(dispatch.contains("activation.current_component = 0U;"));

    const auto phase = generated_function(
        code,
        "void generated_dispatch_phase(entt::registry& registry, const ::cactus_gen::test::FixedTickPhase& phase)");
    CHECK(phase.contains("current_component = kNoComponent;"));
    CHECK_FALSE(phase.contains("route_admits"));
}

TEST_CASE("Codegen EnTT: a lifecycle cycle passes its route table to commit", "[codegen-entt][delivery-cycles]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "trait Offspring\n"
        "template Minion:\n"
        "    Offspring\n"
        "rule Seed:\n"
        "    on tick:\n"
        "        spawn Minion()\n"
        "rule Respawn:\n"
        "    on added Offspring:\n"
        "        spawn Minion()\n",
        program);
    const auto code = CppEnttCodegen::generate(decorated);

    const auto commit = generated_function(code, "void generated_commit_activation(entt::registry& registry) {");
    CHECK(commit.contains("generated_lifecycle_trackers(), GeneratedLifecycleRoutes{});"));
    const auto routes = generated_function(code, "struct GeneratedLifecycleRoutes {");
    CHECK(routes.contains("if (trait_index == 0 && added && component == 0U) {"));
    CHECK(routes.contains("return {.immediate = false, .delayed = true};"));
}

TEST_CASE("Codegen EnTT: an event cycle with no delayed lifecycle trigger passes no route table",
          "[codegen-entt][delivery-cycles]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "event Knock\n"
        "trait Door\n"
        "trait Mark\n"
        "entity Front:\n"
        "    Door\n"
        "rule First:\n"
        "    on tick:\n"
        "        emit Knock to Front\n"
        "rule Answer:\n"
        "    each:\n"
        "        Door\n"
        "    on Knock:\n"
        "        add Mark\n"
        "        emit Knock to self\n"
        "rule Count:\n"
        "    on added Mark:\n"
        "        remove Mark from Front\n",
        program);
    const auto code = CppEnttCodegen::generate(decorated);

    CHECK_FALSE(code.contains("GeneratedLifecycleRoutes"));
    const auto commit = generated_function(code, "void generated_commit_activation(entt::registry& registry) {");
    CHECK(commit.contains("generated_lifecycle_trackers());"));
}

TEST_CASE("Codegen EnTT: selectionless event handler accepts and ignores an optional recipient",
          "[codegen-entt][targeted-event-delivery]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event Contact:\n"
        "    other: entity_id\n"
        "rule Observer:\n"
        "    on Contact:\n"
        "        let x = 1\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("std::optional<entt::entity> cactus_recipient = std::nullopt"));
            CHECK(code.contains("(void)cactus_recipient;"));
            // No recipient-conditioned branch — a selectionless consumer runs
            // once regardless of targeting (targeted-event-delivery,
            // "Selectionless observer receives targeted occurrence once").
            CHECK(!code.contains("cactus_recipient.has_value()"));
        }
    }
}

TEST_CASE("Codegen EnTT: targeted unary handler runs at most once for the recipient, gated on its selection",
          "[codegen-entt][targeted-event-delivery]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event Contact:\n"
        "    other: entity_id\n"
        "trait Health:\n"
        "    var hp: int\n"
        "rule ResolveContact:\n"
        "    each:\n"
        "        Health\n"
        "    on Contact:\n"
        "        hp = hp - 1\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("if (cactus_recipient.has_value()) {"));
            CHECK(code.contains("entt::entity entity = *cactus_recipient;"));
            CHECK(code.contains("if (registry.all_of<::cactus_gen::Health>(entity)) {"));
            // Component access for the targeted branch mirrors the broadcast
            // branch's binding name so the same body text works unmodified.
            CHECK(code.contains("auto& health_comp = registry.get<::cactus_gen::Health>(entity);"));
            // Broadcast fallback for an untargeted occurrence remains the
            // ordinary full-view iteration.
            CHECK(code.contains("registry.view<::cactus_gen::Health>()"));
        }
    }
}

TEST_CASE("Codegen EnTT: targeted external handler dispatch is gated on the recipient satisfying its selection",
          "[codegen-entt][targeted-event-delivery][external-handler]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "event Contact:\n"
        "    other: entity_id\n"
        "trait Health:\n"
        "    var hp: int\n"
        "extern rule ResolveContact:\n"
        "    each:\n"
        "        Health\n"
        "    on Contact:\n"
        "        reads:\n"
        "            Health\n",
        program);

    const auto code = CppEnttCodegen::generate(decorated);
    const auto dispatch = code.find(
        "void generated_dispatch_event(entt::registry& registry, const ::cactus_gen::ContactEvent& occurrence,");
    REQUIRE(dispatch != std::string::npos);
    const auto tail = code.substr(dispatch);
    CHECK(tail.contains("if (target.has_value()) {"));
    CHECK(tail.contains("entt::entity entity = *target;"));
}

TEST_CASE("Codegen EnTT: dotted assignment through a filter alias writes the field instead of shadowing the alias",
          "[codegen-entt][assignment]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event Contact:\n"
        "    amount: int\n"
        "trait Health:\n"
        "    var current: int\n"
        "rule ResolveContact:\n"
        "    each:\n"
        "        Health as hp\n"
        "    on Contact as dmg:\n"
        "        hp.current = hp.current - dmg.amount\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            // The alias `hp` is already declared as a reference to the Health
            // component; the assignment must reuse it via ordinary member
            // access rather than redeclaring it with `auto`, which would be a
            // compile error (redefinition of `hp`).
            CHECK(code.contains("hp.current = cactus::num::sub(hp.current, dmg.amount);"));
            CHECK(!code.contains("auto hp = "));
        }
    }
}

TEST_CASE("Codegen EnTT: range() lowers to a zero-allocation ascending/descending counting loop",
          "[codegen-entt][range]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "event Tally:\n"
        "    n: int\n"
        "rule CountUp:\n"
        "    on tick:\n"
        "        for k in range(0, 5):\n"
        "            emit Tally:\n"
        "                n = k\n",
        program);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "CountUp") {
            continue;
        }
        auto code = EnttSystemEmitter::emit_system(*sys, decorated);

        // No list[T] snapshot (std::vector, or the generic foreach_snapshot_
        // temp) is constructed for the range itself.
        CHECK(!code.contains("std::vector"));
        CHECK(!code.contains("foreach_snapshot_"));

        const auto step_name = extract_temp_name(code, "cactus_gen_range_step_");
        REQUIRE_FALSE(step_name.empty());
        CHECK(code.contains("if (" + step_name + " > 0) {"));
        CHECK(code.contains("} else if (" + step_name + " < 0) {"));
        // No unconditional trailing branch: a step of 0 falls through both
        // arms and executes the loop body zero times.
        CHECK(!code.contains("} else {\n"));
        CHECK(code.contains("for (std::int64_t cactus_gen_range_index_"));
        CHECK(code.contains("[[maybe_unused]] const int k = static_cast<int>(cactus_gen_range_index_"));
    }
}

TEST_CASE("Codegen EnTT: range() descending iteration counts down", "[codegen-entt][range]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "event Tally:\n"
        "    n: int\n"
        "rule CountDown:\n"
        "    on tick:\n"
        "        for k in range(5, 0, -1):\n"
        "            emit Tally:\n"
        "                n = k\n",
        program);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "CountDown") {
            continue;
        }
        auto code             = EnttSystemEmitter::emit_system(*sys, decorated);
        const auto index_name = extract_temp_name(code, "cactus_gen_range_index_");
        const auto step_name  = extract_temp_name(code, "cactus_gen_range_step_");
        REQUIRE_FALSE(index_name.empty());
        CHECK(code.contains(index_name + " < "));
        CHECK(code.contains(index_name + " > "));
        CHECK(code.contains(index_name + " += " + step_name));
    }
}

TEST_CASE("Codegen EnTT: range() begin/end/step expressions are each emitted exactly once", "[codegen-entt][range]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "event Tally:\n"
        "    n: int\n"
        "rule CountRange:\n"
        "    on tick:\n"
        "        for k in range(111 + 0, 222 + 0, 333 + 0):\n"
        "            emit Tally:\n"
        "                n = k\n",
        program);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "CountRange") {
            continue;
        }
        auto code = EnttSystemEmitter::emit_system(*sys, decorated);
        CHECK(count_occurrences(code, "111") == 1);
        CHECK(count_occurrences(code, "222") == 1);
        CHECK(count_occurrences(code, "333") == 1);
    }
}

TEST_CASE("Codegen EnTT: range() default step omits a third argument but still emits step 1", "[codegen-entt][range]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "event Tally:\n"
        "    n: int\n"
        "rule DefaultStep:\n"
        "    on tick:\n"
        "        for k in range(0, 3):\n"
        "            emit Tally:\n"
        "                n = k\n",
        program);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "DefaultStep") {
            continue;
        }
        auto code            = EnttSystemEmitter::emit_system(*sys, decorated);
        const auto step_name = extract_temp_name(code, "cactus_gen_range_step_");
        REQUIRE_FALSE(step_name.empty());
        CHECK(code.contains("const int " + step_name + " = 1;"));
    }
}

// range()'s step need not be a compile-time literal — an author-supplied
// trait field could describe a zero or direction-mismatched span. Confirms
// no unconditional/default branch exists that would run the loop body
// regardless of step, since a non-literal step can't be checked at
// compile time.
TEST_CASE("Codegen EnTT: range() with a non-literal step has no unconditional fallback branch",
          "[codegen-entt][range]") {
    ProgramNode program;
    // A brace-free loop body (`let x = k`, unlike e.g. an `emit` statement's
    // `push_back({.n = k})`) so the only braces between the descending
    // for-loop's increment and end-of-block are the loop's own structural
    // closes, making the brace-counting check below unambiguous.
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "trait Source:\n"
        "    var step_value: int\n"
        "rule CountVariableStep:\n"
        "    each:\n"
        "        Source\n"
        "    on tick:\n"
        "        for k in range(0, 10, step_value):\n"
        "            let x = k\n",
        program);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "CountVariableStep") {
            continue;
        }
        auto code            = EnttSystemEmitter::emit_system(*sys, decorated);
        const auto step_name = extract_temp_name(code, "cactus_gen_range_step_");
        REQUIRE_FALSE(step_name.empty());

        const std::string else_if_text = "} else if (" + step_name + " < 0) {";
        const auto else_if_pos         = code.find(else_if_text);
        REQUIRE(else_if_pos != std::string::npos);
        // The descending for-loop's own increment (its last use of the step
        // temp), after the condition matched above.
        const auto increment_pos = code.find(step_name, else_if_pos + else_if_text.size());
        REQUIRE(increment_pos != std::string::npos);

        // From the increment, the next 3 closing braces are exactly this
        // range's own structural closes: the for-loop, the if/else-if chain,
        // and the enclosing block — with no further branch. Confirms a
        // runtime step of 0 (falling through both `if`/`else if` arms) has no
        // unconditional fallback that would run the loop body anyway.
        auto brace_pos = increment_pos;
        for (int i = 0; i < 3; ++i) {
            brace_pos = code.find('}', brace_pos + 1);
            REQUIRE(brace_pos != std::string::npos);
        }
        const auto own_closes = code.substr(increment_pos, brace_pos + 1 - increment_pos);
        CHECK(!own_closes.contains("else"));
    }
}

static std::string emit_test_func(const std::string& source, const std::string& name) {
    ProgramNode program;
    auto decorated = full_pipeline(source, program);
    for (const auto& decl : program.declarations) {
        const auto* func = std::get_if<FuncNode>(&decl);
        if (func != nullptr && func->name == name) {
            return EnttSystemEmitter::emit_func(*func, decorated);
        }
    }
    FAIL("func '" << name << "' not found");
    return {};
}

TEST_CASE("Codegen EnTT: a func range loop evaluates its bounds once without allocating",
          "[codegen-entt][range][function-loops]") {
    const auto code = emit_test_func(
        "func count(n: int) int:\n"
        "    var total = 0\n"
        "    for i in range(111 + n, 222 + n, 333 + n):\n"
        "        total += i\n"
        "    return total\n",
        "count");
    CHECK(!code.contains("std::vector"));
    CHECK(!code.contains("foreach_snapshot_"));
    CHECK(count_occurrences(code, "111") == 1);
    CHECK(count_occurrences(code, "222") == 1);
    CHECK(count_occurrences(code, "333") == 1);
    CHECK(code.contains("const int i = static_cast<int>(cactus_gen_range_index_"));
}

TEST_CASE("Codegen EnTT: a func range loop counts in int64 in both directions",
          "[codegen-entt][range][function-loops]") {
    const auto code = emit_test_func(
        "func count(a: int, b: int, s: int) int:\n"
        "    var n = 0\n"
        "    for i in range(a, b, s):\n"
        "        n += 1\n"
        "    return n\n",
        "count");
    const auto step_name  = extract_temp_name(code, "cactus_gen_range_step_");
    const auto index_name = extract_temp_name(code, "cactus_gen_range_index_");
    REQUIRE_FALSE(step_name.empty());
    REQUIRE_FALSE(index_name.empty());
    CHECK(code.contains("if (" + step_name + " > 0) {"));
    CHECK(code.contains("} else if (" + step_name + " < 0) {"));
    CHECK(!code.contains("} else {\n"));
    CHECK(count_occurrences(code, "for (std::int64_t " + index_name + " = ") == 2);
    CHECK(count_occurrences(code, index_name + " += " + step_name + ")") == 2);
    CHECK(!code.contains("i += "));
}

TEST_CASE("Codegen EnTT: a func range loop with an omitted step steps by one",
          "[codegen-entt][range][function-loops]") {
    const auto code = emit_test_func(
        "func count(n: int) int:\n"
        "    var c = 0\n"
        "    for i in range(0, n):\n"
        "        c += 1\n"
        "    return c\n",
        "count");
    const auto step_name = extract_temp_name(code, "cactus_gen_range_step_");
    REQUIRE_FALSE(step_name.empty());
    CHECK(code.contains("const int " + step_name + " = 1;"));
}

TEST_CASE("Codegen EnTT: a func list loop iterates a once-evaluated snapshot and returns from the function",
          "[codegen-entt][function-loops]") {
    const auto code = emit_test_func(
        "func first_over(values: list[int], limit: int) int:\n"
        "    for v in values:\n"
        "        if v > limit:\n"
        "            return v\n"
        "    return -1\n",
        "first_over");
    const auto snapshot = extract_temp_name(code, "foreach_snapshot_");
    REQUIRE_FALSE(snapshot.empty());
    CHECK(count_occurrences(code, "values") == 2);
    CHECK(code.contains("for ([[maybe_unused]] const auto& v : " + snapshot + ")"));
    CHECK(code.contains("return v;"));
}

TEST_CASE("Codegen EnTT: vec2/vec3 int arguments are wrapped in static_cast<float> (generic call fallback)",
          "[codegen-entt][range][vector-expressions]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "rule Demo:\n"
        "    on tick:\n"
        "        for k in range(0, 1):\n"
        "            let a = vec2(k, 0.0)\n"
        "            let b = vec3(k, 0, 0.0)\n",
        program);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "Demo") {
            continue;
        }
        auto code = EnttSystemEmitter::emit_system(*sys, decorated);
        // int-kind arguments (the loop variable `k`, and the bare int
        // literal `0`) are cast; the already-float argument `0.0` is not
        // redundantly wrapped.
        CHECK(code.contains("vec2(static_cast<float>(k), 0.0F)"));
        CHECK(code.contains("vec3(static_cast<float>(k), static_cast<float>(0), 0.0F)"));
    }
}

TEST_CASE("Codegen EnTT: vec2 int arguments are wrapped in static_cast<float> (VarAssign pretty-printer)",
          "[codegen-entt][range][vector-expressions]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "rule Demo:\n"
        "    on tick:\n"
        "        var v = vec2(0.0, 0.0)\n"
        "        for k in range(0, 1):\n"
        "            v = vec2(k, 0.0)\n",
        program);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "Demo") {
            continue;
        }
        auto code = EnttSystemEmitter::emit_system(*sys, decorated);
        CHECK(code.contains("static_cast<float>(k)"));
        CHECK(code.contains("0.0F"));
        // The already-float argument isn't redundantly wrapped.
        CHECK(!code.contains("static_cast<float>(0.0F)"));
    }
}

TEST_CASE("Codegen EnTT: color(...) constructor routes through color_from_components",
          "[codegen-entt][vector-expressions]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "rule Demo:\n"
        "    on tick:\n"
        "        let c = color(1.0, 0.0, 0.0, 1.0)\n",
        program);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "Demo") {
            continue;
        }
        auto code = EnttSystemEmitter::emit_system(*sys, decorated);
        CHECK(code.contains("color_from_components(1.0F, 0.0F, 0.0F, 1.0F)"));
        // Never a raw `color(...)` call left un-rewritten.
        CHECK(!code.contains(" color(1.0F"));
    }
}

TEST_CASE("Codegen EnTT: color channel reads and hex literals keep float channels",
          "[codegen-entt][vector-expressions]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "func red_of(c: color) float:\n"
        "    return c.r\n"
        "rule Demo:\n"
        "    on tick:\n"
        "        let c = #FF000080 * 3.0\n"
        "        let r = c.r + red_of(c)\n",
        program);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "Demo") {
            continue;
        }
        auto code = EnttSystemEmitter::emit_system(*sys, decorated);
        CHECK(code.contains("color_from_bytes(255, 0, 0, 128)"));
        CHECK(code.contains("c.r"));
        CHECK(!code.contains("255.0F"));
        CHECK(!code.contains("Color{"));
    }
}

TEST_CASE("Codegen EnTT: color(...) constructor int arguments are wrapped in static_cast<float>",
          "[codegen-entt][range][vector-expressions]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "rule Demo:\n"
        "    on tick:\n"
        "        for k in range(0, 1):\n"
        "            let c = color(k, 0, 0, 1.0)\n",
        program);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "Demo") {
            continue;
        }
        auto code = EnttSystemEmitter::emit_system(*sys, decorated);
        CHECK(
            code.contains("color_from_components(static_cast<float>(k), static_cast<float>(0), "
                          "static_cast<float>(0), 1.0F)"));
    }
}

TEST_CASE("Codegen EnTT: pair-bound color channel read is the raw float channel",
          "[codegen-entt][pair-relations][vector-expressions]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n" +
            pair_codegen_traits() +
            "trait Tint:\n"
            "    var tint: color\n"
            "rule DetectContacts:\n"
            "    pairs:\n"
            "        body:\n"
            "            DynamicBody\n"
            "            Tint\n"
            "        wall:\n"
            "            Solid\n"
            "    on tick:\n"
            "        if body != wall and body[Tint].tint.a > 0.5:\n"
            "            emit Contact:\n"
            "                other = wall\n",
        program);

    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl)) {
            auto code = EnttSystemEmitter::emit_system(*sys, decorated);
            CHECK(code.contains("registry.get<const ::cactus_gen::Tint>(body).tint.a > 0.5F"));
            CHECK(!code.contains("255"));
        }
    }
}

// infer_numeric_kind previously only resolved lexical locals and trait
// fields, so a module-level `const:` identifier (e.g. `PARTICLE_COUNT`)
// mixed with a range loop variable in float arithmetic (the particle-burst
// example's `k * (TAU / PARTICLE_COUNT)` angle-step pattern) produced an
// uncast `int * float` multiplication in generated code — a narrowing
// conversion clang-tidy's bugprone-narrowing-conversions rejects.
TEST_CASE("Codegen EnTT: binary arithmetic mixing a range loop variable with a const casts correctly",
          "[codegen-entt][range]") {
    ProgramNode program;
    auto decorated = full_pipeline(
        "event tick:\n"
        "    dt: float\n"
        "const:\n"
        "    TAU = 6.283185307\n"
        "    PARTICLE_COUNT = 8\n"
        "rule Demo:\n"
        "    on tick:\n"
        "        for k in range(0, PARTICLE_COUNT):\n"
        "            let angle = k * (TAU / PARTICLE_COUNT)\n",
        program);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "Demo") {
            continue;
        }
        auto code = EnttSystemEmitter::emit_system(*sys, decorated);
        CHECK(
            code.contains("static_cast<float>(k) * (::cactus_gen::test::TAU / "
                          "static_cast<float>(::cactus_gen::test::PARTICLE_COUNT))"));
    }
}

// ── SAP-eligible pair rules (spatial-broadphase-runtime) ────────────────────
//
// circles_overlap is declared locally within a module literally named
// "std.collision.flat" so its canonical id matches the recognized target
// exactly, mirroring test_semantic.cpp's spatial-join recognition tests —
// recognition only ever inspects resolved_callee_id's canonical identity,
// never the declaring module's actual provenance.

// The text of the first pair tuple-body lambda.
TEST_CASE("Codegen EnTT: a trait or event parameter is a const reference", "[codegen-entt][trait-parameters]") {
    const auto source = std::string("trait Health:\n"
                                    "    var current: float = 100.0\n"
                                    "event Hit:\n"
                                    "    damage: int\n"
                                    "func is_low(h: Health) bool:\n"
                                    "    return h.current < 30.0\n"
                                    "func is_critical(hit: Hit) bool:\n"
                                    "    return hit.damage > 50\n");
    const auto low = emit_test_func(source, "is_low");
    CHECK(low.contains("bool is_low(const ::cactus_gen::"));
    CHECK(low.contains("::Health& h)"));
    CHECK(low.contains("return (h.current < 30.0F);"));
    const auto critical = emit_test_func(source, "is_critical");
    CHECK(critical.contains("::HitEvent& hit)"));
}

static std::string pair_body_lambda(const std::string& code) {
    const auto start = code.find("auto cactus_gen_pair_body_");
    if (start == std::string::npos) {
        return {};
    }
    return code.substr(start, code.find("\n    };\n", start) - start);
}

static std::string emit_named_rule(const std::string& source,
                                   const std::string& rule_name,
                                   bool index_pair_joins = true) {
    ProgramNode program;
    auto decorated             = full_pipeline(source, program);
    decorated.index_pair_joins = index_pair_joins;
    decorated.ast              = &program;
    record_member_writers(decorated);
    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys != nullptr && sys->name == rule_name) {
            return EnttSystemEmitter::emit_system(*sys, decorated);
        }
    }
    FAIL("rule '" + rule_name + "' not found in the analyzed program");
    return {};
}

TEST_CASE("Codegen EnTT: a pair predicate passes a large trait without copying it",
          "[codegen-entt][trait-parameters]") {
    const auto code = emit_named_rule("trait View:\n"
                                      "    var a: float = 0.0\n"
                                      "    var b: float = 0.0\n"
                                      "    var c: float = 0.0\n"
                                      "    var d: float = 0.0\n"
                                      "    var e: float = 0.0\n"
                                      "    var f: float = 0.0\n"
                                      "    var g: float = 0.0\n"
                                      "    var h: float = 0.0\n"
                                      "    var i: float = 1.0\n"
                                      "trait Unit:\n"
                                      "    var x: float = 0.0\n"
                                      "event tick:\n"
                                      "    dt: float\n"
                                      "event Seen\n"
                                      "func sees(lens: View, x: float) bool:\n"
                                      "    return x * lens.i > lens.a\n"
                                      "rule Look:\n"
                                      "    pairs:\n"
                                      "        camera:\n"
                                      "            View as cv\n"
                                      "        unit:\n"
                                      "            Unit\n"
                                      "    where:\n"
                                      "        sees(cv, unit[Unit].x)\n"
                                      "    on tick:\n"
                                      "        emit Seen\n",
                                      "Look");
    CHECK(code.contains("::sees(cactus_read_camera_0, "));
    CHECK_FALSE(code.contains("View cv"));
    CHECK_FALSE(code.contains("View{"));
}

static const std::string& spatial_join_traits() {
    static const std::string value =
        "trait Transform:\n"
        "    var position: vec2\n"
        "trait Collider:\n"
        "    var radius: float\n"
        "pub func circles_overlap(a_position: vec2, a_radius: float, b_position: vec2, b_radius: float) bool:\n"
        "    return a_radius + b_radius >= 0.0\n"
        "event tick:\n"
        "    dt: float\n"
        "event Contact:\n"
        "    other: entity_id\n";
    return value;
}

TEST_CASE("Codegen EnTT: SAP-eligible pair rule calls the runtime broad phase instead of a hand-rolled sweep",
          "[codegen-entt][spatial-join]") {
    ProgramNode program;
    auto decorated = full_pipeline("module std.collision.flat\n" + spatial_join_traits() +
                                       "rule DetectContact:\n"
                                       "    pairs:\n"
                                       "        a:\n"
                                       "            Transform\n"
                                       "            Collider\n"
                                       "        b:\n"
                                       "            Transform\n"
                                       "            Collider\n"
                                       "    where:\n"
                                       "        circles_overlap(a[Transform].position, a[Collider].radius, "
                                       "b[Transform].position, b[Collider].radius)\n"
                                       "    on tick:\n"
                                       "        emit Contact:\n"
                                       "            other = b\n",
                                   program);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "DetectContact") {
            continue;
        }
        auto code = EnttSystemEmitter::emit_system(*sys, decorated);
        // Runtime-owned SAP API called with the same ordinal-sorted snapshot
        // machinery every pair rule already builds.
        CHECK(code.contains("cactus::runtime::entt_backend::circle_proxy("));
        CHECK(code.contains("cactus::runtime::entt_backend::SapBroadPhase2D"));
        CHECK(code.contains(".sync(cactus_gen_sap_proxies)"));
        CHECK(code.contains("cactus_gen_sap.candidate_pairs()"));
        // The recognized predicate is still re-verified per tuple (SAP's
        // candidates are a conservative superset), via the exact same
        // synthesized-guard/body-emission machinery as before.
        CHECK(code.contains("::cactus_gen::stdlib::collision::flat::circles_overlap("));
        // No hand-rolled sort/sweep/candidate-generation loop of its own: the
        // untargeted (broadcast) branch no longer contains the plain nested
        // Cartesian double-loop. The recipient-targeted branch precedes it and
        // keeps its own (unrelated, already-cheap) incident-tuple loop shapes.
        const auto broadcast_branch = code.find("} else {");
        REQUIRE(broadcast_branch != std::string::npos);
        CHECK(code.find("for (auto a : a_snapshot)", broadcast_branch) == std::string::npos);
        CHECK(code.find("for (auto b : b_snapshot)", broadcast_branch) == std::string::npos);
        CHECK(code.find("std::ranges::sort", broadcast_branch) == std::string::npos);
    }
}

// dot is declared locally within a module literally named "std.math.vec2" so
// its canonical id matches the recognized target exactly, mirroring
// spatial_join_traits() above.
static const std::string& manual_dot_spatial_join_traits() {
    static const std::string value =
        "trait Transform:\n"
        "    var position: vec2\n"
        "trait Collider:\n"
        "    var radius: float\n"
        "pub func dot(a: vec2, b: vec2) float:\n"
        "    return 0.0\n"
        "event tick:\n"
        "    dt: float\n"
        "event Contact:\n"
        "    other: entity_id\n";
    return value;
}

TEST_CASE("Codegen EnTT: manual dot-product where: shape calls the runtime broad phase instead of a hand-rolled sweep",
          "[codegen-entt][spatial-join]") {
    ProgramNode program;
    auto decorated =
        full_pipeline("module std.math.vec2\n" + manual_dot_spatial_join_traits() +
                          "rule DetectContact:\n"
                          "    pairs:\n"
                          "        a:\n"
                          "            Transform\n"
                          "            Collider\n"
                          "        b:\n"
                          "            Transform\n"
                          "            Collider\n"
                          "    where:\n"
                          "        dot(b[Transform].position - a[Transform].position, b[Transform].position - "
                          "a[Transform].position) < (a[Collider].radius + b[Collider].radius) * "
                          "(a[Collider].radius + b[Collider].radius)\n"
                          "    on tick:\n"
                          "        emit Contact:\n"
                          "            other = b\n",
                      program);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "DetectContact") {
            continue;
        }
        auto code = EnttSystemEmitter::emit_system(*sys, decorated);
        CHECK(code.contains("cactus::runtime::entt_backend::circle_proxy("));
        CHECK(code.contains("cactus::runtime::entt_backend::SapBroadPhase2D"));
        CHECK(code.contains(".sync(cactus_gen_sap_proxies)"));
        CHECK(code.contains("cactus_gen_sap.candidate_pairs()"));
    }
}

// Registered under alias "collision", matching examples/bouncy-bubbles/main.cactus's
// `use std.collision.flat as collision` and circles_overlap's real stdlib
// signature (stdlib/std/collision/flat.cactus), so this fixture exercises the
// same recognized-call shape that example now relies on for its
// DetectBubbleContact rule (add-sap-broadphase).
static ModuleImports bouncy_bubbles_collision_imports() {
    ImportedSymbols syms;
    syms.module_name = "std.collision.flat";

    TypeInfo vec2_type;
    vec2_type.kind = TypeKind::Vec2;
    TypeInfo float_type;
    float_type.kind = TypeKind::Float;
    TypeInfo bool_type;
    bool_type.kind = TypeKind::Bool;

    ResolvedFunc func;
    func.name           = "circles_overlap";
    func.module_name    = "std.collision.flat";
    func.is_pub         = true;
    func.effect_summary = std::unordered_set<std::string>{};
    func.params         = {
        ResolvedParam{.name = "a_position", .type = vec2_type},
        ResolvedParam{.name = "a_radius", .type = float_type},
        ResolvedParam{.name = "b_position", .type = vec2_type},
        ResolvedParam{.name = "b_radius", .type = float_type},
    };
    func.return_type              = bool_type;
    const auto symbol             = make_symbol_id(SymbolKind::Func, "std.collision.flat", "circles_overlap");
    func.symbol_id                = symbol;
    func.canonical_id             = make_canonical_id(symbol);
    syms.funcs["circles_overlap"] = std::move(func);

    ModuleImports imports;
    imports.modules["collision"] = std::move(syms);
    return imports;
}

TEST_CASE("Codegen EnTT: bouncy-bubbles' migrated DetectBubbleContact where: shape calls the runtime broad phase",
          "[codegen-entt][spatial-join]") {
    ProgramNode program;
    const auto imports = bouncy_bubbles_collision_imports();
    auto decorated     = full_pipeline(
        "trait Bubble:\n"
        "    var velocity: vec2\n"
        "trait CircleCollider:\n"
        "    var radius: float\n"
        "trait WorldTransform:\n"
        "    var position: vec2\n"
        "event tick:\n"
        "    dt: float\n"
        "event BubbleBounce:\n"
        "    new_velocity: vec2\n"
        "rule DetectBubbleContact:\n"
        "    pairs:\n"
        "        a:\n"
        "            Bubble\n"
        "            CircleCollider\n"
        "            WorldTransform\n"
        "        b:\n"
        "            Bubble\n"
        "            CircleCollider\n"
        "            WorldTransform\n"
        "    where:\n"
        "        a != b\n"
        "        collision.circles_overlap(a[WorldTransform].position, "
        "a[CircleCollider].radius, b[WorldTransform].position, b[CircleCollider].radius)\n"
        "    on tick:\n"
        "        emit BubbleBounce to a:\n"
        "            new_velocity = a[Bubble].velocity\n",
        program,
        imports);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "DetectBubbleContact") {
            continue;
        }
        auto code = EnttSystemEmitter::emit_system(*sys, decorated);
        CHECK(code.contains("cactus::runtime::entt_backend::circle_proxy("));
        CHECK(code.contains("cactus::runtime::entt_backend::SapBroadPhase2D"));
    }
}

TEST_CASE("Codegen EnTT: cross-domain pair rule with a recognized-shape call builds proxies from both snapshots",
          "[codegen-entt][spatial-join]") {
    ProgramNode program;
    auto decorated = full_pipeline("module std.collision.flat\n" + spatial_join_traits() +
                                       "trait Wall:\n"
                                       "    var active: bool = true\n"
                                       "rule DetectContact:\n"
                                       "    pairs:\n"
                                       "        a:\n"
                                       "            Transform\n"
                                       "            Collider\n"
                                       "        b:\n"
                                       "            Transform\n"
                                       "            Collider\n"
                                       "            Wall\n"
                                       "    where:\n"
                                       "        circles_overlap(a[Transform].position, a[Collider].radius, "
                                       "b[Transform].position, b[Collider].radius)\n"
                                       "    on tick:\n"
                                       "        emit Contact:\n"
                                       "            other = b\n",
                                   program);

    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys == nullptr || sys->name != "DetectContact") {
            continue;
        }
        auto code = EnttSystemEmitter::emit_system(*sys, decorated);
        const auto broadcast_branch = code.find("} else {");
        REQUIRE(broadcast_branch != std::string::npos);
        CHECK(code.find("for (auto a : a_snapshot)", broadcast_branch) == std::string::npos);
        const auto a_proxies = code.find("< a_snapshot.size(); ++cactus_gen_sap_i)", broadcast_branch);
        const auto b_proxies = code.find("< b_snapshot.size(); ++cactus_gen_sap_i)", broadcast_branch);
        REQUIRE(a_proxies != std::string::npos);
        REQUIRE(b_proxies != std::string::npos);
        CHECK(code.find("cactus::runtime::entt_backend::SapSide::Left", a_proxies) < b_proxies);
        CHECK(code.find("cactus::runtime::entt_backend::SapSide::Right", b_proxies) != std::string::npos);
        CHECK(code.find("cactus::runtime::entt_backend::SapBroadPhase2D", b_proxies) != std::string::npos);
    }
}

static const std::string& volume_join_traits() {
    static const std::string value =
        "const:\n"
        "    PROBE = 0.5\n"
        "trait Body:\n"
        "    var position: vec3\n"
        "    var radius: float\n"
        "trait Solid:\n"
        "    var position: vec3\n"
        "    var size: vec3\n"
        "    var rotation: quat\n"
        "pub func sphere_box_overlap(sphere_position: vec3, sphere_radius: float, box_position: vec3, box_size: vec3, "
        "box_rotation: quat) bool:\n"
        "    return sphere_radius >= 0.0\n"
        "event tick:\n"
        "    dt: float\n";
    return value;
}

static std::string emit_sphere_box_rule(const std::string& bindings, const std::string& predicate) {
    return emit_named_rule("module std.collision.volume\n" + volume_join_traits() + "rule Detect:\n    pairs:\n" +
                               bindings + "    where:\n        " + predicate + "\n    on tick:\n        let x = 1\n",
                           "Detect",
                           false);
}

TEST_CASE("Codegen EnTT: sphere-box pair rule builds sphere and box proxies from both snapshots",
          "[codegen-entt][spatial-join]") {
    const auto code = emit_sphere_box_rule("        actor:\n            Body\n        wall:\n            Solid\n",
                                           "sphere_box_overlap(actor[Body].position, actor[Body].radius + PROBE, "
                                           "wall[Solid].position, wall[Solid].size, wall[Solid].rotation)");
    const auto actor_loop = code.find("< actor_snapshot.size(); ++cactus_gen_sap_i)");
    const auto wall_loop  = code.find("< wall_snapshot.size(); ++cactus_gen_sap_i)");
    REQUIRE(actor_loop != std::string::npos);
    REQUIRE(wall_loop != std::string::npos);
    // Targeted delivery keeps its incident-tuple loops ahead of the broad phase.
    const auto targeted = code.find("if (cactus_recipient.has_value())");
    REQUIRE(targeted != std::string::npos);
    CHECK(code.find("for (auto wall : wall_snapshot)", targeted) < actor_loop);
    CHECK(code.find("for (auto actor : actor_snapshot)", targeted) < actor_loop);
    const auto sphere = code.find("cactus::runtime::entt_backend::sphere_proxy(actor, cactus_gen_sap_i, ", actor_loop);
    const auto box    = code.find("cactus::runtime::entt_backend::box_proxy(wall, cactus_gen_sap_i, ", wall_loop);
    REQUIRE(sphere != std::string::npos);
    REQUIRE(box != std::string::npos);
    CHECK(code.find("SapSide::Left", sphere) < wall_loop);
    CHECK(code.find("SapSide::Right", box) != std::string::npos);
    // Each slot is rewritten for its own binding, constants included.
    const auto sphere_line = code.substr(sphere, code.find('\n', sphere) - sphere);
    CHECK(sphere_line.contains("PROBE"));
    CHECK(!sphere_line.contains("wall"));
    const auto box_line = code.substr(box, code.find('\n', box) - box);
    CHECK(box_line.contains(".size"));
    CHECK(box_line.contains(".rotation"));
    CHECK(!box_line.contains("actor"));
    CHECK(code.contains("cactus::runtime::entt_backend::SapBroadPhase3D"));
    CHECK(code.contains("for (const auto& cactus_gen_sap_pair : cactus_gen_sap.candidate_pairs())"));
    CHECK(code.contains("cactus_gen_sap_proxies[cactus_gen_sap_pair.left].entity, cactus_gen_sap_proxies[cactus_gen_sap_pair.right].entity"));
}

TEST_CASE("Codegen EnTT: a shape on the right binding builds right-side proxies",
          "[codegen-entt][spatial-join]") {
    const auto code = emit_sphere_box_rule("        wall:\n            Solid\n        actor:\n            Body\n",
                                           "sphere_box_overlap(actor[Body].position, actor[Body].radius, "
                                           "wall[Solid].position, wall[Solid].size, wall[Solid].rotation)");
    CHECK(code.contains("sphere_proxy(actor, cactus_gen_sap_i, cactus::runtime::entt_backend::SapSide::Right, "));
    CHECK(code.contains("box_proxy(wall, cactus_gen_sap_i, cactus::runtime::entt_backend::SapSide::Left, "));
}

// ── Persistent binding indexes ──────────────────────────────────────────────

static std::string indexed_join_source(const std::string& extra, const std::string& box_size = "wall[Solid].size") {
    return "module std.collision.volume\n" + volume_join_traits() +
           "trait Tuning:\n"
           "    var margin: float = 0.0\n"
           "trait Moving\n"
           "trait Hits:\n"
           "    var count: int = 0\n"
           "entity Game:\n"
           "    Tuning\n"
           "    Solid\n"
           "rule Detect:\n"
           "    pairs:\n"
           "        actor:\n"
           "            Body\n"
           "            Hits\n"
           "        wall:\n"
           "            Solid\n"
           "    where:\n"
           "        sphere_box_overlap(actor[Body].position, actor[Body].radius, wall[Solid].position, " +
           box_size +
           ", wall[Solid].rotation)\n"
           "    reduce per actor:\n"
           "        hits = count()\n"
           "    on tick:\n"
           "        actor[Hits].count = hits\n" +
           extra;
}

static std::string emit_indexed_join(const std::string& source, bool index_pair_joins = true) {
    ProgramNode program;
    auto decorated             = full_pipeline(source, program);
    decorated.index_pair_joins = index_pair_joins;
    decorated.ast              = &program;
    record_member_writers(decorated);
    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys != nullptr && sys->name == "Detect") {
            return EnttSystemEmitter::emit_system(*sys, decorated);
        }
    }
    FAIL("rule 'Detect' not found");
    return {};
}

TEST_CASE("Codegen EnTT: a reduced spatial pass keeps an unwritten binding in a persistent index",
          "[codegen-entt][spatial-join][binding-index]") {
    const auto code = emit_indexed_join(indexed_join_source(""));
    CHECK(code.contains("auto& cactus_index_wall = cactus::runtime::entt_backend::shared_binding_index<cactus::runtime::entt_backend::SpatialBindingIndex3D, "));
    CHECK(code.contains("cactus_index_wall.tracker().follow<"));
    CHECK(code.contains("cactus_found.is_static = !(false);"));
    CHECK(code.contains("box_proxy(wall, 0, cactus::runtime::entt_backend::SapSide::Right"));
    CHECK(code.contains("cactus_index_wall.candidates("));
    CHECK(code.contains(", cactus_dynamic, cactus_candidates);"));
    CHECK_FALSE(code.contains("wall_snapshot"));
    CHECK_FALSE(code.contains("SapBroadPhase3D"));
}

TEST_CASE("Codegen EnTT: a spatial index leaves out the traits its binding excludes",
          "[codegen-entt][spatial-join][binding-index][pair-without]") {
    auto source           = indexed_join_source("");
    const std::string old = "        wall:\n            Solid\n";
    const auto at         = source.find(old);
    REQUIRE(at != std::string::npos);
    source.replace(at, old.size(), old + "            without: Moving\n");
    const auto code    = emit_indexed_join(source);
    const auto watch   = code.find(".tracker().follow<");
    REQUIRE(watch != std::string::npos);
    const auto watched = code.substr(watch, code.find('\n', watch) - watch);
    CHECK(watched.contains("Moving"));
    CHECK(code.contains("(entt::exclude<"));
    CHECK(code.contains("&& !registry.any_of<"));
    CHECK(code.contains("cactus_index_wall.candidates("));
}

// The reduced Detect rule as a plain pass: one handler call per overlapping tuple.
static std::string plain_join_source() {
    auto source           = indexed_join_source("");
    const std::string old = "    reduce per actor:\n        hits = count()\n    on tick:\n        actor[Hits].count = hits\n";
    const auto at         = source.find(old);
    REQUIRE(at != std::string::npos);
    return source.replace(at, old.size(), "    on tick:\n        let x = 1\n");
}

TEST_CASE("Codegen EnTT: a plain spatial pass walks its left binding against an indexed right binding",
          "[codegen-entt][spatial-join][binding-index]") {
    const auto code = emit_indexed_join(plain_join_source());
    CHECK(code.contains("auto& cactus_index_wall = cactus::runtime::entt_backend::shared_binding_index<cactus::runtime::entt_backend::SpatialBindingIndex3D, "));
    CHECK(code.contains("for (const auto actor : actor_snapshot) {"));
    CHECK(code.contains("cactus_index_wall.candidates("));
    CHECK(code.contains(", cactus_dynamic, cactus_candidates);"));
    CHECK_FALSE(code.contains("SapBroadPhase3D"));

    const auto unindexed = emit_indexed_join(plain_join_source(), false);
    CHECK(unindexed.contains("SapBroadPhase3D"));
    CHECK_FALSE(unindexed.contains("cactus_index_wall"));
}

TEST_CASE("Codegen EnTT: an indexed plain pass filters its indexed binding and finds every tuple before running any",
          "[codegen-entt][spatial-join][binding-index]") {
    auto source           = plain_join_source();
    const std::string old = "    where:\n";
    const auto at         = source.find(old);
    REQUIRE(at != std::string::npos);
    source.insert(at + old.size(), "        wall[Solid].size.x > 0.5\n");
    const auto code = emit_indexed_join(source);
    REQUIRE(code.contains("cactus_index_wall.candidates("));
    CHECK(code.contains("if (cactus_keep_wall(wall)) { cactus_indexed_tuples.emplace_back(actor, wall); }"));
    const auto collected = code.find("cactus_indexed_tuples.emplace_back(actor, wall)");
    const auto replayed  = code.find("for (const auto& [cactus_left, cactus_right] : cactus_indexed_tuples) {");
    REQUIRE(replayed != std::string::npos);
    CHECK(collected < replayed);
}

TEST_CASE("Codegen EnTT: members a handler may move are dynamic in the index",
          "[codegen-entt][spatial-join][binding-index]") {
    const auto code = emit_indexed_join(indexed_join_source("rule Slide:\n"
                                                            "    each:\n"
                                                            "        Moving\n"
                                                            "        Solid as solid\n"
                                                            "    on tick:\n"
                                                            "        solid.position.x += 1.0\n"
                                                            "rule Grow:\n"
                                                            "    on tick:\n"
                                                            "        Game[Solid].size.x += 1.0\n"));
    CHECK(code.contains("auto& cactus_index_wall = "));
    CHECK(code.contains("registry.all_of<::cactus_gen::Moving, ::cactus_gen::Solid>(wall)"));
    CHECK(code.contains("wall == ::cactus_gen::detail::generated_named_slots()."));
    CHECK(code.contains("cactus_index_wall.bound_dynamic("));
}

TEST_CASE("Codegen EnTT: no index when every member may move, a slot reads a named entity, or indexing is off",
          "[codegen-entt][spatial-join][binding-index]") {
    const auto all_written = emit_indexed_join(indexed_join_source("rule Drift:\n"
                                                                   "    each:\n"
                                                                   "        Solid as solid\n"
                                                                   "    on tick:\n"
                                                                   "        solid.position.x += 1.0\n"));
    CHECK_FALSE(all_written.contains("SpatialBindingIndex3D"));
    CHECK(all_written.contains("SapBroadPhase3D"));

    const auto named_slot = emit_indexed_join(indexed_join_source("", "wall[Solid].size * Game[Tuning].margin"));
    CHECK_FALSE(named_slot.contains("SpatialBindingIndex3D"));

    const auto disabled = emit_indexed_join(indexed_join_source(""), false);
    CHECK_FALSE(disabled.contains("SpatialBindingIndex3D"));
    CHECK(disabled.contains("SapBroadPhase3D"));
}

static std::string equality_join_source(const std::string& field_kind) {
    return "trait Cell:\n"
           "    " + field_kind + " x: int\n"
           "    let owner: entity_id\n"
           "trait Probe:\n"
           "    var x: int = 0\n"
           "    var owner: entity_id\n"
           "    var found: int = 0\n"
           "event tick:\n"
           "    dt: float\n"
           "rule Detect:\n"
           "    pairs:\n"
           "        probe:\n"
           "            Probe\n"
           "        cell:\n"
           "            Cell\n"
           "    where:\n"
           "        probe[Probe].found >= 0 and cell[Cell].x == probe[Probe].x and probe[Probe].owner == cell[Cell].owner\n"
           "    reduce per probe:\n"
           "        matches = count()\n"
           "    on tick:\n"
           "        probe[Probe].found = matches\n";
}

TEST_CASE("Codegen EnTT: an equality join with an unranged int key uses a flat hashed index",
          "[codegen-entt][equality-join][binding-index]") {
    const auto code = emit_indexed_join(equality_join_source("let"));
    CHECK(code.contains("auto& cactus_index_cell = cactus::runtime::entt_backend::shared_binding_index<cactus::runtime::entt_backend::FlatKeyIndex<2>, "));
    CHECK(code.contains("cactus_index_cell.find(registry, "));
    CHECK(code.contains("equality_key_part("));
    CHECK_FALSE(code.contains("DenseKeyIndex"));
    CHECK_FALSE(code.contains("cell_snapshot"));

    // Only the entity key is left: each member's block is its owner.
    const auto var_field = emit_indexed_join(equality_join_source("var"));
    CHECK(var_field.contains("DenseKeyIndex<0>"));
    CHECK(var_field.contains(".block = registry.get<const ::cactus_gen::Cell>(cell).owner"));
    CHECK(var_field.contains(".block = cactus_read_probe_0.owner"));

    CHECK_FALSE(emit_indexed_join(equality_join_source("let"), false).contains("KeyIndex"));
}

static std::string ranged_join_source(const std::string& container_key) {
    return "enum Kind:\n"
           "    Stone\n"
           "    Glass\n"
           "    Wood\n"
           "const:\n"
           "    LEVELS = 4\n"
           "trait Volume:\n"
           "    let min_x: int = 0\n"
           "    let max_x: int = 3\n"
           "trait Cell:\n"
           "    let volume: entity_id\n"
           "    let x: int in range(volume[Volume].min_x, volume[Volume].max_x + 1)\n"
           "    let level: int in range(1, LEVELS)\n"
           "    let lit: bool\n"
           "    let kind: Kind\n"
           "trait Probe:\n"
           "    var volume: entity_id\n"
           "    var x: float = 0.0\n"
           "    var level: int = 0\n"
           "    var lit: bool = false\n"
           "    var kind: Kind = Kind.Stone\n"
           "    var found: int = 0\n"
           "event tick:\n"
           "    dt: float\n"
           "rule Detect:\n"
           "    pairs:\n"
           "        probe:\n"
           "            Probe\n"
           "        cell:\n"
           "            Cell\n"
           "    where:\n"
           "        " + container_key + "cell[Cell].x == probe[Probe].x and cell[Cell].level == probe[Probe].level and "
           "cell[Cell].lit == probe[Probe].lit and cell[Cell].kind == probe[Probe].kind\n"
           "    reduce per probe:\n"
           "        matches = count()\n"
           "    on tick:\n"
           "        probe[Probe].found = matches\n";
}

TEST_CASE("Codegen EnTT: ranged, enum and bool keys use a dense index within each container",
          "[codegen-entt][equality-join][binding-index]") {
    const auto code = emit_indexed_join(ranged_join_source("cell[Cell].volume == probe[Probe].volume and "));
    CHECK(code.contains("shared_binding_index<cactus::runtime::entt_backend::DenseKeyIndex<4>, "));
    CHECK_FALSE(code.contains("FlatKeyIndex"));
    CHECK(code.contains(".block = registry.get<const ::cactus_gen::Cell>(cell).volume"));
    CHECK(code.contains(".block = cactus_read_probe_0.volume"));
    CHECK(code.contains("dense_key_part(cactus_read_probe_0.x)"));
    // Extents come from the container's fields, constants, and the enum's size.
    CHECK(code.contains("registry.try_get<::cactus_gen::Volume>(cactus_block)"));
    CHECK(code.contains("->min_x"));
    CHECK(code.contains("std::pair<std::int64_t, std::int64_t>{1, ::cactus_gen::"));
    CHECK(code.contains("LEVELS}"));
    CHECK(code.contains("std::pair<std::int64_t, std::int64_t>{0, 2}"));
    CHECK(code.contains("std::pair<std::int64_t, std::int64_t>{0, 3}"));
    CHECK(code.contains("cactus_index_cell.find(registry, "));

    // Without the container in the key, each query looks in every container.
    const auto implicit = emit_indexed_join(ranged_join_source(""));
    CHECK(implicit.contains("DenseKeyIndex<4>"));
    CHECK(implicit.contains(".block = registry.get<const ::cactus_gen::Cell>(cell).volume"));
    CHECK(implicit.contains("cactus_index_cell.find_any_block(registry, "));
}

static std::string identity_join_source(const std::string& extra_key) {
    return "trait Cell:\n"
           "    let x: int\n"
           "trait Probe:\n"
           "    var x: int = 0\n"
           "    var target: entity_id\n"
           "    var found: int = 0\n"
           "event tick:\n"
           "    dt: float\n"
           "rule Detect:\n"
           "    pairs:\n"
           "        probe:\n"
           "            Probe\n"
           "        cell:\n"
           "            Cell\n"
           "    where:\n"
           "        cell == probe[Probe].target" + extra_key + "\n"
           "    reduce per probe:\n"
           "        matches = count()\n"
           "    on tick:\n"
           "        probe[Probe].found = matches\n";
}

TEST_CASE("Codegen EnTT: an identity join looks the entity up directly and keeps no index",
          "[codegen-entt][equality-join][binding-index]") {
    const auto code = emit_indexed_join(identity_join_source(""));
    CHECK_FALSE(code.contains("KeyIndex"));
    CHECK_FALSE(code.contains(".tracker().follow<"));
    CHECK_FALSE(code.contains("cactus_index_cell"));
    CHECK_FALSE(code.contains("cell_snapshot"));
    const auto member = code.find("named_alive<::cactus_gen::Cell>(registry, cell)");
    const auto fold   = code.find("cactus_fold(probe, cell);");
    REQUIRE(member != std::string::npos);
    REQUIRE(fold != std::string::npos);
    CHECK(member < fold);

    const auto unindexed = emit_indexed_join(identity_join_source(""), false);
    CHECK(unindexed.contains("cell_snapshot"));
    CHECK_FALSE(unindexed.contains("named_alive<"));
}

TEST_CASE("Codegen EnTT: an identity key decides the plan and the fold still checks the other keys",
          "[codegen-entt][equality-join][binding-index]") {
    const auto code = emit_indexed_join(identity_join_source(" and cell[Cell].x == probe[Probe].x"));
    CHECK_FALSE(code.contains("KeyIndex"));
    CHECK(code.contains("named_alive<::cactus_gen::Cell>(registry, cell)"));
    const auto lambda = code.find("auto cactus_fold = [&]");
    REQUIRE(lambda != std::string::npos);
    CHECK(code.find(".x == ", lambda) != std::string::npos);
}

// A rule `Detect` over grid cells `a` and `b`; `head` precedes `where:`, `clauses` follow it.
static std::string neighbor_join_source(const std::string& predicate,
                                        const std::string& clauses,
                                        const std::string& head = "") {
    return "trait Cell:\n"
           "    let x: int in range(0, 8)\n"
           "    let y: int in range(0, 8)\n"
           "    let id: int = 0\n"
           "    var open: bool = false\n"
           "    var best: int = 0\n"
           "event tick:\n"
           "    dt: float\n"
           "event Touch:\n"
           "    id: int\n"
           "rule Detect:\n"
           "    pairs:\n"
           "        a:\n"
           "            Cell\n"
           "        b:\n"
           "            Cell\n" +
           head + "    where:\n        " + predicate + "\n" + clauses;
}

static const std::string kFourNeighbors =
    "(b[Cell].x == a[Cell].x + 1 and b[Cell].y == a[Cell].y) or (b[Cell].x == a[Cell].x - 1 and b[Cell].y == a[Cell].y) or "
    "(b[Cell].y == a[Cell].y + 1 and b[Cell].x == a[Cell].x) or (b[Cell].y == a[Cell].y - 1 and b[Cell].x == a[Cell].x)";

static const std::string kEmitTouch = "    on tick:\n        emit Touch:\n            id = b[Cell].id\n";

TEST_CASE("Codegen EnTT: a plain four-neighbor rule looks neighbors up instead of walking the product",
          "[codegen-entt][equality-join][binding-index]") {
    const auto code = emit_indexed_join(neighbor_join_source(kFourNeighbors, kEmitTouch));
    CHECK(code.contains("shared_binding_index<cactus::runtime::entt_backend::DenseKeyIndex<2>, "));
    CHECK(count_occurrences(code, "cactus_index_b.find(registry, ") == 4);
    CHECK(code.contains("merge_equality_candidates(registry, cactus_matches);"));
    CHECK(code.contains("for (const auto a : a_snapshot) {"));
    CHECK(code.contains("for (const auto b : cactus_matches) {"));
    // The full product only remains for a targeted event.
    CHECK(count_occurrences(code, "for (auto b : b_snapshot)") == 1);

    // A lone chain needs no merge.
    const auto single = emit_indexed_join(neighbor_join_source("b[Cell].x == a[Cell].x + 1 and b[Cell].y == a[Cell].y", kEmitTouch));
    CHECK(count_occurrences(single, "cactus_index_b.find(registry, ") == 1);
    CHECK_FALSE(single.contains("merge_equality_candidates"));

    // A shared key joins each branch's key: two lookups, one per branch.
    const auto shared = emit_indexed_join(neighbor_join_source(
        "b[Cell].y == a[Cell].y\n        (b[Cell].x == a[Cell].x + 1) or (b[Cell].x == a[Cell].x - 1)", kEmitTouch));
    CHECK(shared.contains("DenseKeyIndex<2>"));
    CHECK(count_occurrences(shared, "cactus_index_b.find(registry, ") == 2);

    // The right binding's own filter still applies to each looked-up member.
    const auto filtered = emit_indexed_join(neighbor_join_source(kFourNeighbors + "\n        b[Cell].open", kEmitTouch));
    CHECK(filtered.contains("if (cactus_keep_b(b)) {"));

    const auto disabled = emit_indexed_join(neighbor_join_source(kFourNeighbors, kEmitTouch), false);
    CHECK_FALSE(disabled.contains("KeyIndex"));
    CHECK(count_occurrences(disabled, "for (auto b : b_snapshot)") == 2);
}

TEST_CASE("Codegen EnTT: ordered and limited neighbor rules buffer the looked-up tuples",
          "[codegen-entt][equality-join][binding-index]") {
    const auto code = emit_indexed_join(neighbor_join_source(kFourNeighbors,
                                                             "    limit: 1 per a\n    on tick:\n        a[Cell].best = b[Cell].id\n",
                                                             "    order by: b[Cell].id desc\n"));
    CHECK(count_occurrences(code, "cactus_index_b.find(registry, ") == 4);
    CHECK(code.contains("std::vector<std::pair<entt::entity, entt::entity>> "));
}

TEST_CASE("Codegen EnTT: reduced neighbor rules fold looked-up members, per group or in total",
          "[codegen-entt][equality-join][binding-index]") {
    const auto grouped = emit_indexed_join(neighbor_join_source(
        kFourNeighbors, "    reduce per a:\n        n = count()\n    on tick:\n        a[Cell].best = n\n"));
    CHECK(count_occurrences(grouped, "cactus_index_b.find(registry, ") == 4);
    CHECK(grouped.contains("merge_equality_candidates(registry, cactus_matches);"));
    CHECK(grouped.contains("cactus_fold(a, b);"));
    CHECK_FALSE(grouped.contains("b_snapshot"));

    const auto total = emit_indexed_join(neighbor_join_source(
        kFourNeighbors, "    reduce:\n        n = count()\n    on tick:\n        emit Touch:\n            id = n\n"));
    CHECK(count_occurrences(total, "cactus_index_b.find(registry, ") == 4);
    CHECK_FALSE(total.contains("cactus_group_live"));
    CHECK(total.contains("cactus_fold(a, b);"));
}

TEST_CASE("Codegen EnTT: identity branches look each named member up directly",
          "[codegen-entt][equality-join][binding-index]") {
    const auto code = emit_indexed_join(
        "trait Cell:\n"
        "    let x: int\n"
        "trait Probe:\n"
        "    var left: entity_id\n"
        "    var right: entity_id\n"
        "    var found: int = 0\n"
        "event tick:\n"
        "    dt: float\n"
        "rule Detect:\n"
        "    pairs:\n"
        "        probe:\n"
        "            Probe\n"
        "        cell:\n"
        "            Cell\n"
        "    where:\n"
        "        cell == probe[Probe].left or cell == probe[Probe].right\n"
        "    reduce per probe:\n"
        "        matches = count()\n"
        "    on tick:\n"
        "        probe[Probe].found = matches\n");
    CHECK_FALSE(code.contains("KeyIndex"));
    CHECK(count_occurrences(code, "cactus_matches.push_back(cactus_named);") == 2);
    CHECK(code.contains("merge_equality_candidates(registry, cactus_matches);"));
}

TEST_CASE("Codegen EnTT: initializing a project starts a new binding-index epoch",
          "[codegen-entt][binding-index]") {
    ProgramNode program;
    auto decorated = full_pipeline("trait Pos:\n    var x: float = 0.0\nentity Thing:\n    Pos\n", program);
    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(generated_function(code, "void generated_init_project").contains("reset_world(registry);"));
}

static std::string linked_codegen(const std::string& case_name,
                                  const std::map<std::string, std::string>& modules,
                                  const std::string& root);

static const std::string kDrawVertex = "        v.world_position = xf.position + v.corner * particle.age\n";
static const std::string kDrawFragment = "        f.frag_color = f.tint\n";

// A drawing rule `Draw` over WorldTransform and Particle in the sprites layer, linked with the real stdlib.
static std::string drawing_rule_codegen(const std::string& case_name,
                                        const std::string& clauses,
                                        const std::string& vertex   = kDrawVertex,
                                        const std::string& fragment = kDrawFragment,
                                        const std::string& late         = "",
                                        const std::string& declarations = "",
                                        const std::string& uses         = "") {
    const std::string source = "module drawing_codegen\n"
                               "use std.core\n"
                               "use std.color as color\n"
                               "use std.math as math\n"
                               "use std.transform.flat as tf\n"
                               "use std.render.layers as layers\n" +
                               uses + declarations +
                               "const:\n"
                               "    LAYER = 2\n"
                               "    HALF_SIZE = 200.0 * 0.5\n"
                               "enum Mood:\n"
                               "    Calm\n"
                               "    Wild\n"
                               "trait Particle:\n"
                               "    var age: float = 0.0\n"
                               "    var depth: float = 0.0\n"
                               "    var level: int = 0\n"
                               "    var lift: vec3 = vec3(0.0, 0.0, 0.0)\n"
                               "    var mood: Mood = Mood.Calm\n"
                               "trait Hidden\n"
                               "entity Spark:\n"
                               "    tf.WorldTransform\n"
                               "    Particle\n"
                               "entity Veiled:\n"
                               "    tf.WorldTransform\n"
                               "    Particle\n"
                               "    Hidden\n"
                               "rule Draw:\n"
                               "    each:\n"
                               "        tf.WorldTransform as xf\n"
                               "        Particle as particle\n" +
                               clauses + "    group: layers.sprites\n" + late + "    on render.vertex as v:\n" + vertex + "    on render.fragment as f:\n" +
                               fragment;
    return linked_codegen("drawing_" + case_name, {{"drawing_codegen", source}}, "drawing_codegen");
}

// The draw function, whose embedded shader text may itself hold a closing brace line.
static std::string draw_function(const std::string& code) {
    const auto start = code.find("void draw_draw(entt::registry& registry)");
    REQUIRE(start != std::string::npos);
    const auto shaders = code.find("kFragmentShader = R\"GLSL(", start);
    REQUIRE(shaders != std::string::npos);
    const auto end = code.find("\n}\n\n", code.find(")GLSL\";", shaders));
    REQUIRE(end != std::string::npos);
    return code.substr(start, end - start + 3);
}

// A stage handler's `let` local may be named like a GLSL reserved word (`half`), so every local is mangled.
TEST_CASE("Codegen EnTT: drawing-rule `let` locals are mangled to avoid GLSL reserved words",
          "[codegen-entt][drawing-rules]") {
    const auto code = drawing_rule_codegen("reserved_word",
                                           "",
                                           "        let half = 10.0\n"
                                           "        v.world_position = xf.position + v.corner * half\n");
    CHECK(code.contains("let_half"));
    CHECK(!code.contains("float half"));
}

TEST_CASE("Codegen EnTT: a drawing rule accepts vec2 + vec2 * float, matching an ordinary handler body",
          "[codegen-entt][drawing-rules]") {
    const auto code = drawing_rule_codegen("vector_ops",
                                           "",
                                           "        let half_size = 5.0\n"
                                           "        v.world_position = xf.position + v.corner * half_size\n");
    CHECK(code.contains("world_position = (row_xf_position + (corner * let_half_size));"));
}

TEST_CASE("Codegen EnTT: a drawing rule still rejects vec2 + color", "[codegen-entt][drawing-rules]") {
    const std::string source =
        "module drawing_invalid\n"
        "use std.core\n"
        "use std.transform.flat as tf\n"
        "entity Spark:\n"
        "    tf.WorldTransform\n"
        "rule Draw:\n"
        "    each:\n"
        "        tf.WorldTransform as xf\n"
        "    on render.vertex as v:\n"
        "        v.world_position = xf.position + v.tint_out\n"
        "    on render.fragment as f:\n"
        "        f.frag_color = f.tint\n";
    const auto linked = cactus_test::link_sources(
        std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "codegen_entt_linked" / "drawing_invalid",
        {{"drawing_invalid", source}},
        "drawing_invalid");
    CHECK(linked.has_errors());
}

// Where a drawing rule's loop over its walked storage starts.
static constexpr const char* kWalkedRows = "cactus_walk.reach()";

TEST_CASE("Codegen EnTT: a drawing rule reads each row's value from its own trait", "[codegen-entt][drawing-rules]") {
    const auto draw = draw_function(drawing_rule_codegen("row_values", ""));
    CHECK(draw.contains("particle_comp.age"));
    CHECK(draw.contains("world_transform_comp.position"));
    CHECK(!draw.contains("world_transform_comp.age"));
}

TEST_CASE("Codegen EnTT: a drawing rule draws only entities with every each: trait, oldest first",
          "[codegen-entt][drawing-rules]") {
    const auto draw = draw_function(drawing_rule_codegen("domain", ""));
    // The rows come oldest first from one storage held in creation order, tested for the other trait.
    CHECK(draw.contains("creation_ordered_storage<"));
    CHECK(draw.contains("cactus_walk.reach()"));
    CHECK(draw.contains(".contains(entity)) {"));
    CHECK_FALSE(draw.contains("creation_ordered(registry, view)"));
}

TEST_CASE("Codegen EnTT: a drawing rule held by a fixed-end relation test walks its held rows",
          "[codegen-entt][drawing-rules][held-rows]") {
    const auto draw = draw_function(drawing_rule_codegen("held",
                                                         "    without: Hidden\n",
                                                         kDrawVertex,
                                                         kDrawFragment,
                                                         "    where: Seen(Spark, self) and particle.level > 1\n",
                                                         "relation Seen:\n"
                                                         "    from: Particle\n"
                                                         "    to: Particle\n"));
    CHECK(draw.contains("cactus::runtime::entt_backend::HeldRows<::cactus_gen::drawing_codegen::Seen, "
                        "cactus::runtime::entt_backend::FixedEnd::From, "
                        "entt::exclude_t<::cactus_gen::drawing_codegen::Hidden>, "));
    CHECK(draw.contains(".rows(registry, ::cactus_gen::detail::generated_named_slots().drawing_codegen.Spark, "
                        "\"Draw\")"));
    // Every held row has the row: only the rest of where: is tested.
    CHECK_FALSE(draw.contains("relation_store<::cactus_gen::drawing_codegen::Seen>(registry).contains("));
    CHECK(draw.contains("(particle.level > 1)"));
    CHECK_FALSE(draw.contains("creation_ordered(registry, view)"));
    CHECK_FALSE(draw.contains(kWalkedRows));
}

TEST_CASE("Codegen EnTT: a drawing rule skips entities with a without: trait", "[codegen-entt][drawing-rules]") {
    const auto draw = draw_function(drawing_rule_codegen("without", "    without: Hidden\n"));
    CHECK(draw.contains("registry.storage<::cactus_gen::drawing_codegen::Hidden>()"));
    CHECK(draw.contains("if (cactus_any_drawing_codegen_hidden_comp && cactus_pool_drawing_codegen_hidden_comp.contains(entity)) {"));
}

TEST_CASE("Codegen EnTT: a drawing rule skips rows that fail where: before recording them",
          "[codegen-entt][drawing-rules]") {
    const auto draw =
        draw_function(drawing_rule_codegen("where", "", kDrawVertex, kDrawFragment, "    where: particle.age < 1.0\n"));
    const auto guard  = draw.find("particle.age < 1.0");
    const auto upload = draw.find("cactus_rows.push_back(");
    REQUIRE(guard != std::string::npos);
    REQUIRE(upload != std::string::npos);
    CHECK(guard < upload);
    CHECK(draw.contains("continue;"));
}

TEST_CASE("Codegen EnTT: a drawing rule draws in order by: order", "[codegen-entt][drawing-rules]") {
    const auto draw = draw_function(drawing_rule_codegen("order_by", "    order by: particle.depth asc\n"));
    // The walk notes whether each row's keys follow the row before; only rows that came out of order are
    // gathered with their keys and sorted.
    CHECK(draw.contains("cactus_key_compare(cactus_previous, cactus_current) > 0"));
    CHECK(draw.contains("if (cactus_disordered) {"));
    CHECK(draw.contains("cactus_keyed.push_back("));
    CHECK(draw.contains("count_key_sort();"));
    CHECK(!draw.contains("creation_ordered(registry, view)"));
}

TEST_CASE("Codegen EnTT: a drawing rule sorts only the rows that pass where:", "[codegen-entt][drawing-rules]") {
    const auto draw = draw_function(drawing_rule_codegen(
        "order_by_where", "    order by: particle.depth asc\n", kDrawVertex, kDrawFragment, "    where: particle.age < 1.0\n"));
    const auto gather = draw.find("if (cactus_disordered) {");
    REQUIRE(gather != std::string::npos);
    const auto guard = draw.find("particle.age < 1.0", gather);
    const auto push  = draw.find("cactus_keyed.push_back(", gather);
    REQUIRE(guard != std::string::npos);
    REQUIRE(push != std::string::npos);
    CHECK(guard < push);
}

TEST_CASE("Codegen EnTT: int, vec3 and enum row values reach the shader", "[codegen-entt][drawing-rules]") {
    const auto code = drawing_rule_codegen("value_types",
                                           "",
                                           "        let k = particle.level / 2\n"
                                           "        let wild = particle.mood == Mood.Wild\n"
                                           "        v.world_position = xf.position + v.corner * particle.lift.x\n"
                                           "        if wild or k > 1:\n"
                                           "            v.tint_out = #FF0000FF\n");
    CHECK(code.contains("in int a_row_particle_level;"));
    CHECK(code.contains("in vec3 a_row_particle_lift;"));
    CHECK(code.contains("in int a_row_particle_mood;"));
    CHECK(code.contains("(row_particle_mood == 1)"));
    CHECK(code.contains("int let_k = cactus_div(row_particle_level, 2);"));
    CHECK(code.contains("int vertex_index = gl_VertexID;"));
    const auto draw = draw_function(code);
    CHECK(draw.contains(".row_particle_level = drawing_codegen_particle_comp.level"));
    CHECK(draw.contains("drawing_codegen_particle_comp.lift"));
    CHECK(draw.contains("static_cast<int>(drawing_codegen_particle_comp.mood)"));
    CHECK(!draw.contains("set_drawing_rule_uniform("));
}

TEST_CASE("Codegen EnTT: a stage converts an int operand of a float operation", "[codegen-entt][drawing-rules]") {
    const auto code = drawing_rule_codegen(
        "mixed_operands", "", "        v.world_position = xf.position + v.corner * (particle.level * 0.5)\n");
    CHECK(code.contains("(float(row_particle_level) * 0.5)"));
}

TEST_CASE("Codegen EnTT: a stage emits each reachable func once, callees first", "[codegen-entt][drawing-rules]") {
    const auto code = drawing_rule_codegen("functions",
                                           "",
                                           kDrawVertex,
                                           "        f.frag_color = color.with_alpha(f.tint, outer(f.uv.x) + outer(f.uv.y))\n",
                                           "",
                                           "func inner(x: float) float:\n"
                                           "    if x < 0.0:\n"
                                           "        return 0.0\n"
                                           "    var total = 0.0\n"
                                           "    for i in range(0, 3):\n"
                                           "        total += x * i\n"
                                           "    return total\n"
                                           "func outer(x: float) float:\n"
                                           "    return inner(x) * 2.0\n");
    const auto fragment = code.substr(code.find("kFragmentShader"));
    const auto inner    = fragment.find("float drawing_codegen_inner(float let_x)");
    const auto outer    = fragment.find("float drawing_codegen_outer(float let_x)");
    const auto main     = fragment.find("void main()");
    REQUIRE(inner != std::string::npos);
    REQUIRE(outer != std::string::npos);
    CHECK(inner < outer);
    CHECK(outer < main);
    CHECK(fragment.find("float drawing_codegen_inner(", inner + 1) == std::string::npos);
    CHECK(fragment.contains("for (int let_i = 0; let_i < 3; let_i += 1)"));
    CHECK(fragment.contains("return 0.0;"));
    CHECK(fragment.contains("(drawing_codegen_outer(uv.x) + drawing_codegen_outer(uv.y))"));
}

TEST_CASE("Codegen EnTT: a stage func's struct result is a shader struct", "[codegen-entt][drawing-rules]") {
    const auto code = drawing_rule_codegen("struct_result",
                                           "",
                                           kDrawVertex,
                                           "        f.frag_color = color.with_alpha(f.tint, split(f.uv.x).a)\n",
                                           "",
                                           "struct Pair:\n"
                                           "    a: float\n"
                                           "    b: int\n"
                                           "func split(x: float) Pair:\n"
                                           "    return Pair(b = 1, a = x)\n");
    const auto fragment = code.substr(code.find("kFragmentShader"));
    CHECK(fragment.contains("struct drawing_codegen_Pair {\n    float f_a;\n    int f_b;\n};"));
    CHECK(fragment.contains("return drawing_codegen_Pair(let_x, 1);"));
    CHECK(fragment.contains("drawing_codegen_split(uv.x).f_a"));
}

TEST_CASE("Codegen EnTT: every std.math function has a shader translation", "[codegen-entt][drawing-rules]") {
    const auto code = drawing_rule_codegen(
        "math_table",
        "",
        kDrawVertex,
        "        let a = f.uv.x\n"
        "        let p = f.uv\n"
        "        let q = vec3(a, a, a)\n"
        "        var s = math.sin(a) + math.cos(a) + math.atan2(a, 1.0) + math.pow(a, 2.0) + math.sqrt(a)\n"
        "        s += math.abs(a) + math.min(a, 0.5) + math.max(a, 0.5) + math.lerp(a, 1.0, 0.5)\n"
        "        s += math.clamp(a, 0.0, 1.0) + math.radians(a) + math.degrees(a)\n"
        "        s += math.floor(a) + math.ceil(a) + math.round(a)\n"
        "        s += v2.length(p) + v2.normalize(p).x + v2.dot(p, p) + v2.lerp(p, p, 0.5).x + v2.distance(p, p)\n"
        "        s += v2.angle(p) + v2.clamp(p, p, p).x + v2.rotate(p, a).x\n"
        "        s += v3.length(q) + v3.normalize(q).x + v3.dot(q, q) + v3.cross(q, q).x + v3.lerp(q, q, 0.5).x\n"
        "        s += v3.distance(q, q) + v3.reflect(q, q).x + v3.clamp(q, q, q).x + v3.rotate(q, q, a).x\n"
        "        f.frag_color = color.with_alpha(f.tint, s)\n",
        "",
        "",
        "use std.math.vec2 as v2\nuse std.math.vec3 as v3\n");
    const auto fragment = code.substr(code.find("kFragmentShader"));
    for (const char* helper : {"cactus_sin(",
                               "cactus_cos(",
                               "cactus_atan2(",
                               "cactus_pow(",
                               "cactus_sqrt(",
                               "cactus_min(",
                               "cactus_max(",
                               "cactus_lerp(",
                               "cactus_clamp(",
                               "cactus_to_int(",
                               "cactus_round(",
                               "cactus_normalize2(",
                               "cactus_normalize3(",
                               "cactus_rotate2(",
                               "cactus_rotate3("}) {
        INFO(helper);
        CHECK(fragment.contains(helper));
    }
}

TEST_CASE("Codegen EnTT: a stage handler inlines a derived scalar constant into GLSL",
          "[codegen-entt][const][drawing-rules]") {
    const auto code = drawing_rule_codegen(
        "derived_constant", "", "        v.world_position = xf.position + v.corner * HALF_SIZE\n");
    CHECK(code.contains("(corner * (200.0 * 0.5))"));
}

TEST_CASE("Codegen EnTT: tint_out defaults to white and uv_out to uv", "[codegen-entt][drawing-rules]") {
    const auto code = drawing_rule_codegen("defaults", "");
    CHECK(code.contains("vec4 tint_out = vec4(1.0, 1.0, 1.0, 1.0);"));
    CHECK(code.contains("vec2 uv_out = uv;"));
}

TEST_CASE("Codegen EnTT: a tint above 1.0 reaches the fragment stage unclamped", "[codegen-entt][drawing-rules]") {
    const auto code = drawing_rule_codegen("bright_tint",
                                           "",
                                           kDrawVertex + "        v.tint_out = color(2.0, 0.5, 0.5, 1.0)\n",
                                           "        f.frag_color = color(f.tint.r * 0.5, f.tint.g, f.tint.b, 1.0)\n");
    CHECK(code.contains("tint_out = vec4(2.0, 0.5, 0.5, 1.0);"));
    CHECK(code.contains("out vec4 v_tint;"));
    CHECK(code.contains("in vec4 v_tint;"));
    CHECK(!code.contains("clamp(tint"));
    CHECK(!code.contains("clamp(frag_color.rgb"));
}

TEST_CASE("Codegen EnTT: the fragment stage outputs cover and light premultiplied, alphas clamped",
          "[codegen-entt][drawing-rules]") {
    const auto code = drawing_rule_codegen("cover_and_light",
                                           "",
                                           kDrawVertex,
                                           "        f.frag_color = #00000080\n"
                                           "        f.light = f.tint * 3.0\n");
    CHECK(code.contains("vec4 light = vec4(0.0, 0.0, 0.0, 0.0);"));
    CHECK(code.contains("float cover_alpha = clamp(frag_color.a, 0.0, 1.0);"));
    CHECK(code.contains("float light_alpha = clamp(light.a, 0.0, 1.0);"));
    CHECK(code.contains("finalColor = vec4(frag_color.rgb * cover_alpha + light.rgb * light_alpha, cover_alpha);"));
}

namespace {

std::string texture_codegen(const std::string& case_name, const std::string& fragment, const std::string& funcs = "") {
    const std::string source = "module drawing_textures\n"
                               "use std.core\n"
                               "use std.transform.flat as tf\n"
                               "use std.render.layers as layers\n"
                               "use std.render.textures as textures\n"
                               "asset Soft: texture = \"soft.png\"\n"
                               "trait Skin:\n"
                               "    let image: texture_id\n"
                               "entity Tile:\n"
                               "    tf.WorldTransform\n"
                               "    Skin:\n"
                               "        image = Soft\n" +
                               funcs +
                               "rule Tiles:\n"
                               "    each:\n"
                               "        tf.WorldTransform as xf\n"
                               "        Skin as skin\n"
                               "    group: layers.sprites\n"
                               "    on render.vertex as v:\n"
                               "        v.world_position = xf.position + v.corner\n"
                               "    on render.fragment as f:\n" +
                               fragment;
    return linked_codegen("drawing_textures_" + case_name, {{"drawing_textures", source}}, "drawing_textures");
}

std::string tiles_draw(const std::string& code) {
    const auto start = code.find("void tiles_draw(entt::registry& registry)");
    REQUIRE(start != std::string::npos);
    const auto shaders_end = code.find(")GLSL\";", code.find("kFragmentShader", start));
    REQUIRE(shaders_end != std::string::npos);
    return code.substr(start, code.find("\n}\n\n", shaders_end) - start);
}

}  // namespace

TEST_CASE("Codegen EnTT: a row's texture is a sampler bound per texture run",
          "[codegen-entt][drawing-rules][textures]") {
    const auto code = texture_codegen("row", "        f.frag_color = textures.sample(skin.image, f.uv)\n");
    CHECK(code.contains("uniform sampler2D u_skin_image;"));
    CHECK(code.contains("frag_color = cactus_sample(u_skin_image, uv);"));
    CHECK(code.contains("vec4 cactus_sample(sampler2D texture_unit, vec2 uv)"));
    const auto draw = tiles_draw(code);
    const auto loop = draw.find(kWalkedRows);
    const auto bind = draw.find("bind_drawing_rule_texture(");
    REQUIRE(loop != std::string::npos);
    REQUIRE(bind != std::string::npos);
    CHECK(bind > loop);
    CHECK(draw.contains("skin_comp.image"));
    CHECK(draw.contains("cactus_runs.push_back("));
}

TEST_CASE("Codegen EnTT: an asset texture is bound once per draw", "[codegen-entt][drawing-rules][textures]") {
    const auto draw = tiles_draw(texture_codegen("asset", "        f.light = textures.sample(Soft, f.uv)\n"));
    const auto loop = draw.find(kWalkedRows);
    const auto bind = draw.find("bind_drawing_rule_texture(");
    REQUIRE(loop != std::string::npos);
    REQUIRE(bind != std::string::npos);
    CHECK(bind < loop);
}

TEST_CASE("Codegen EnTT: a named entity's texture is bound once per draw", "[codegen-entt][drawing-rules][textures]") {
    const auto draw = tiles_draw(texture_codegen("named", "        f.light = textures.sample(Tile[Skin].image, f.uv)\n"));
    const auto loop = draw.find(kWalkedRows);
    const auto bind = draw.find("bind_drawing_rule_texture(");
    REQUIRE(loop != std::string::npos);
    REQUIRE(bind != std::string::npos);
    CHECK(bind < loop);
}

TEST_CASE("Codegen EnTT: a func samples through its texture parameter and stays out of C++",
          "[codegen-entt][drawing-rules][textures]") {
    const auto code = texture_codegen("helper",
                                      "        f.light = soft(skin.image, f.uv)\n",
                                      "func soft(tex: texture_id, uv: vec2) color:\n"
                                      "    return textures.sample(tex, uv) * 0.5\n");
    CHECK(code.contains("vec4 drawing_textures_soft(sampler2D let_tex, vec2 let_uv)"));
    CHECK(code.contains("light = drawing_textures_soft(u_skin_image, uv);"));
    CHECK(!code.contains("CactusColor soft("));
}

TEST_CASE("Codegen EnTT: a flat camera shows in a viewport of a volume program",
          "[codegen-entt][camera][viewport]") {
    const std::string source = "module flat_map\n"
                               "use std.core\n"
                               "use std.transform.volume as tv\n"
                               "use std.camera.volume as eye\n"
                               "use std.camera.flat as map\n"
                               "use std.camera.viewport as vp\n"
                               "pub entity Main:\n"
                               "    eye.Camera\n"
                               "    tv.WorldTransform\n"
                               "    vp.Viewport\n"
                               "pub entity Map:\n"
                               "    map.Camera\n"
                               "    vp.Viewport\n";
    const auto code = linked_codegen("flat_map_volume", {{"flat_map", source}}, "flat_map");

    CHECK(code.contains("Camera2D cactus_gen_translate_camera_2d("));
    CHECK(code.contains("const bool cactus_gen_flat = registry.all_of<::cactus_gen::stdlib::camera::flat::Camera>(cactus_gen_vp_ent);"));
    CHECK(code.contains("!cactus_gen_flat && registry.all_of<::cactus_gen::stdlib::camera::volume::Camera>(cactus_gen_vp_ent)"));
}

namespace {

// A surface viewport GameView and a Mirror linked to it, around `body`.
std::string surface_codegen(const std::string& case_name, const std::string& body) {
    const std::string source = "module drawing_surfaces\n"
                               "use std.core\n"
                               "use std.transform.flat as tf\n"
                               "use std.camera.flat as cam\n"
                               "use std.camera.viewport as vp\n"
                               "use std.render.layers as layers\n"
                               "use std.render.shapes as shapes\n"
                               "use std.render.textures as textures\n"
                               "trait Mirror:\n"
                               "    let source: vp.Surface\n"
                               "pub entity GameView:\n"
                               "    cam.Camera\n"
                               "    vp.Viewport\n"
                               "    vp.Surface:\n"
                               "        scale = 0.5\n"
                               "entity Glass:\n"
                               "    tf.WorldTransform\n"
                               "    Mirror:\n"
                               "        source = GameView\n"
                               "rule DropMirrors:\n"
                               "    each: Mirror\n"
                               "    on lost Mirror.source:\n"
                               "        destroy\n" +
                               body;
    return linked_codegen("drawing_surfaces_" + case_name, {{"drawing_surfaces", source}}, "drawing_surfaces");
}

std::string shows_rule(const std::string& fragment) {
    return "rule Shows:\n"
           "    each:\n"
           "        tf.WorldTransform as xf\n"
           "        Mirror as mirror\n"
           "    group: layers.sprites\n"
           "    on render.vertex as v:\n"
           "        v.world_position = xf.position + v.corner\n"
           "    on render.fragment as f:\n" +
           fragment;
}

std::string draw_of(const std::string& code, const std::string& function) {
    const auto start = code.find("void " + function + "(entt::registry& registry)");
    REQUIRE(start != std::string::npos);
    const auto shaders_end = code.find(")GLSL\";", code.find("kFragmentShader", start));
    REQUIRE(shaders_end != std::string::npos);
    return code.substr(start, code.find("\n}\n\n", shaders_end) - start);
}

const std::string kBox = "entity Box:\n"
                         "    tf.WorldTransform\n"
                         "    shapes.Shape:\n"
                         "        type = shapes.ShapeType.Rectangle\n"
                         "        size = vec2(1.0, 1.0)\n";

}  // namespace

TEST_CASE("Codegen EnTT: a named surface is bound once per draw", "[codegen-entt][drawing-rules][surfaces]") {
    const auto code =
        surface_codegen("named", shows_rule("        f.frag_color = textures.sample_surface(GameView[vp.Surface], f.uv)\n"));
    CHECK(code.contains("vec4 cactus_sample_surface(sampler2D surface, vec2 uv)"));
    CHECK(code.contains("frag_color = cactus_sample_surface(u_read_"));
    const auto draw = draw_of(code, "shows_draw");
    const auto loop = draw.find(kWalkedRows);
    const auto bind = draw.find("bind_drawing_rule_surface(");
    REQUIRE(loop != std::string::npos);
    REQUIRE(bind != std::string::npos);
    CHECK(bind < loop);
    CHECK_FALSE(draw.contains("bind_drawing_rule_texture("));
}

TEST_CASE("Codegen EnTT: a linked surface is bound per run of rows", "[codegen-entt][drawing-rules][surfaces]") {
    const auto code = surface_codegen(
        "link", shows_rule("        f.frag_color = textures.sample_surface(mirror.source[vp.Surface], f.uv)\n"));
    const auto draw = draw_of(code, "shows_draw");
    const auto loop = draw.find(kWalkedRows);
    REQUIRE(loop != std::string::npos);
    CHECK(draw.find("surface_owner(", loop) != std::string::npos);
    CHECK(draw.contains("cactus_runs.push_back("));
    CHECK(draw.contains("bind_drawing_rule_surface("));
}

TEST_CASE("Codegen EnTT: a row's own surface is bound per run of rows", "[codegen-entt][drawing-rules][surfaces]") {
    const auto code = surface_codegen("row",
                                      "rule Thumbnails:\n"
                                      "    each:\n"
                                      "        vp.Surface as surface\n"
                                      "    group: layers.sprites\n"
                                      "    on render.vertex as v:\n"
                                      "        v.screen_position = v.corner * 10.0\n"
                                      "    on render.fragment as f:\n"
                                      "        f.frag_color = textures.sample_surface(surface, f.uv)\n");
    const auto draw = draw_of(code, "thumbnails_draw");
    const auto loop = draw.find(kWalkedRows);
    REQUIRE(loop != std::string::npos);
    CHECK(draw.find("surface_owner(", loop) != std::string::npos);
    CHECK(draw.contains("bind_drawing_rule_surface("));
}

TEST_CASE("Codegen EnTT: a surface viewport draws through the runtime's viewport target",
          "[codegen-entt][viewport][surfaces]") {
    const auto code = surface_codegen("loop", kBox);
    CHECK(code.contains("prepare_viewport_surfaces<"));
    CHECK(code.contains("begin_viewport_draw("));
    CHECK(code.contains("end_viewport_draw();"));
    CHECK_FALSE(code.contains("BeginScissorMode("));
}

TEST_CASE("Codegen EnTT: renderers test OnlyIn only when a program may use it", "[codegen-entt][viewport][surfaces]") {
    const auto plain = surface_codegen("plain_selection", kBox);
    CHECK_FALSE(plain.contains("ActiveViewSelection<"));
    const auto limited = surface_codegen("limited_selection",
                                         kBox + "entity Lamp:\n"
                                                "    tf.WorldTransform\n"
                                                "    shapes.Shape:\n"
                                                "        type = shapes.ShapeType.Circle\n"
                                                "        size = vec2(1.0, 1.0)\n"
                                                "    vp.OnlyIn:\n"
                                                "        viewport = GameView\n");
    CHECK(limited.contains("ActiveViewSelection<"));
}

TEST_CASE("Codegen EnTT: a program that imports viewport but has none draws without a viewport loop",
          "[codegen-entt][viewport]") {
    const std::string source = "module no_viewports\n"
                               "use std.core\n"
                               "use std.transform.flat as tf\n"
                               "use std.camera.flat as cam\n"
                               "use std.camera.viewport as vp\n"
                               "use std.render.shapes as shapes\n" +
                               kBox;
    const auto code = linked_codegen("no_viewports", {{"no_viewports", source}}, "no_viewports");
    CHECK_FALSE(code.contains("cactus_gen_vps"));
}

TEST_CASE("Codegen EnTT: color.with_alpha is translated from its body", "[codegen-entt][drawing-rules]") {
    const auto code =
        drawing_rule_codegen("with_alpha", "", kDrawVertex, "        f.frag_color = color.with_alpha(f.tint, 0.5)\n");
    CHECK(code.contains("vec4 std_color_with_alpha(vec4 let_base, float let_alpha)"));
    CHECK(code.contains("frag_color = std_color_with_alpha(tint, 0.5);"));
}

TEST_CASE("Codegen EnTT: the fragment stage reads its row's value", "[codegen-entt][drawing-rules]") {
    const auto code = drawing_rule_codegen(
        "fragment_row", "", kDrawVertex, "        f.frag_color = color.with_alpha(f.tint, particle.depth)\n");
    const auto fragment_start = code.find("in vec4 v_tint;");
    REQUIRE(fragment_start != std::string::npos);
    CHECK(code.find("flat in float f_row_particle_depth;", fragment_start) != std::string::npos);
    CHECK(code.contains("flat out float f_row_particle_depth;"));
    CHECK(draw_function(code).contains("particle_comp.depth"));
}

TEST_CASE("Codegen EnTT: a named read is set once per draw, a link read once per row",
          "[codegen-entt][drawing-rules]") {
    const std::string source =
        "module drawing_reads\n"
        "use std.core\n"
        "use std.transform.flat as tf\n"
        "use std.camera.viewport as vp\n"
        "trait Beam:\n"
        "    let sink: tf.WorldTransform\n"
        "entity Sink:\n"
        "    tf.WorldTransform\n"
        "entity Ray:\n"
        "    Beam:\n"
        "        sink = Sink\n"
        "rule DropBeams:\n"
        "    each: Beam\n"
        "    on lost Beam.sink:\n"
        "        destroy\n"
        "rule Beams:\n"
        "    each:\n"
        "        Beam as beam\n"
        "    on render.vertex as v:\n"
        "        let half = vp.Screen[vp.ScreenSize].size.x * 0.01\n"
        "        v.world_position = beam.sink[tf.WorldTransform].position + v.corner * half\n"
        "    on render.fragment as f:\n"
        "        f.frag_color = f.tint\n";
    const auto code = linked_codegen("drawing_reads", {{"drawing_reads", source}}, "drawing_reads");
    const auto start = code.find("void beams_draw(entt::registry& registry)");
    REQUIRE(start != std::string::npos);
    const auto draw = code.substr(start, code.find("\n}\n\n", code.find("kFragmentShader", start)) - start);
    const auto loop = draw.find(kWalkedRows);
    REQUIRE(loop != std::string::npos);
    const auto named = draw.find("ScreenSize");
    REQUIRE(named != std::string::npos);
    CHECK(named < loop);
    const auto link = draw.find(".sink");
    REQUIRE(link != std::string::npos);
    CHECK(link > loop);
}

TEST_CASE("Codegen EnTT: world space draws through the camera, screen space without it",
          "[codegen-entt][drawing-rules]") {
    const auto world  = draw_function(drawing_rule_codegen("world_space", ""));
    const auto screen = draw_function(
        drawing_rule_codegen("screen_space", "", "        v.screen_position = vec2(10.0, 10.0) + v.corner\n"));
    CHECK(world.contains("begin_drawing_rule(cactus_batch, *shader, true)"));
    CHECK(screen.contains("begin_drawing_rule(cactus_batch, *shader, false)"));
}

// ── Conditional expressions and value match ────────────────────────────────

static const std::string& conditional_codegen_prelude() {
    static const std::string value =
        "event tick:\n"
        "    dt: float\n"
        "enum Mode:\n"
        "    Idle\n"
        "    Run\n"
        "    Flee\n"
        "const:\n"
        "    FAST = true\n"
        "    STEP = if FAST: 2.0 else: 1.0\n"
        "    LEVEL = 2\n"
        "    GAIN = match LEVEL:\n"
        "        1 => 0.5\n"
        "        2 => 1.0\n"
        "        _ => 2.0\n"
        "trait Actor:\n"
        "    var mode: Mode = Mode.Idle\n"
        "    var hp: int = 0\n"
        "    var speed: float = 0.0\n"
        "pub extern func pick() int\n";
    return value;
}

static std::string conditional_codegen(const std::string& declarations) {
    ProgramNode program;
    auto decorated = full_pipeline(conditional_codegen_prelude() + declarations, program);
    return CppEnttCodegen::generate(decorated);
}

TEST_CASE("Codegen EnTT: conditional expressions and value match lower without placeholders",
          "[codegen-entt][conditional-expressions]") {
    const auto code = conditional_codegen(
        "func cost(mode: Mode) int:\n"
        "    var c = 0\n"
        "    match mode:\n"
        "        Mode.Idle =>\n"
        "            c = 1\n"
        "        _ =>\n"
        "            c = 2\n"
        "    return c\n"
        "rule R:\n"
        "    each:\n"
        "        Actor as a\n"
        "    on tick:\n"
        "        a.hp = if a.speed > 1.0: 1 else if a.speed > 0.5: 2 else: 3\n"
        "        let s = match a.mode:\n"
        "            Mode.Idle => 0.0\n"
        "            _ => STEP\n"
        "        a.speed = s\n"
        "        match a.hp:\n"
        "            0 =>\n"
        "                a.speed = 1.0\n"
        "            -1 =>\n"
        "                a.speed = 2.0\n"
        "            _ =>\n"
        "                a.speed = 3.0\n");
    CHECK(!code.contains("unsupported expr"));
    CHECK(code.contains("? 1 : cactus_chosen("));
    CHECK(code.contains("== -1"));
    CHECK(code.contains("LEVEL == 1) ? 0.5F : cactus_chosen((("));
    CHECK(code.contains("LEVEL == 2) ? 1.0F : 2.0F)))"));
}

TEST_CASE("Codegen EnTT: a match subject is evaluated once", "[codegen-entt][conditional-expressions]") {
    const auto code = conditional_codegen(
        "rule R:\n"
        "    each:\n"
        "        Actor as a\n"
        "    on tick:\n"
        "        a.speed = match pick():\n"
        "            0 => 1.0\n"
        "            1 => 2.0\n"
        "            _ => 3.0\n"
        "        match pick():\n"
        "            0 =>\n"
        "                a.hp = 1\n"
        "            1 =>\n"
        "                a.hp = 2\n"
        "            _ =>\n"
        "                a.hp = 3\n");
    CHECK(count_occurrences(code, "pick()") == 2);
}

TEST_CASE("Codegen EnTT: an exhaustive match emits its last arm unconditionally",
          "[codegen-entt][conditional-expressions]") {
    const auto code = conditional_codegen(
        "rule R:\n"
        "    each:\n"
        "        Actor as a\n"
        "    on tick:\n"
        "        a.speed = match a.mode:\n"
        "            Mode.Idle => 0.0\n"
        "            Mode.Run => 1.0\n"
        "            Mode.Flee => 2.0\n"
        "        match a.mode:\n"
        "            Mode.Idle =>\n"
        "                a.hp = 1\n"
        "            Mode.Run =>\n"
        "                a.hp = 2\n"
        "            Mode.Flee =>\n"
        "                a.hp = 3\n");
    CHECK(code.contains("Mode::Run"));
    CHECK(!code.contains("Mode::Flee"));
}

TEST_CASE("Codegen EnTT: conditional expressions are accepted in rule clauses",
          "[codegen-entt][conditional-expressions]") {
    const auto code = conditional_codegen(
        "rule R:\n"
        "    each:\n"
        "        Actor as a\n"
        "    order by:\n"
        "        if a.hp > 0: a.speed else: 0.0 desc\n"
        "    where:\n"
        "        if a.hp > 0: a.speed > 1.0 else: false\n"
        "    when:\n"
        "        if FAST: STEP > 1.0 else: false\n"
        "    on tick:\n"
        "        a.hp += 1\n");
    CHECK(!code.contains("unsupported expr"));
    CHECK(count_occurrences(code, "? (a.speed > 1.0F) : false)") >= 1);
}

TEST_CASE("Codegen EnTT: only the selected branch evaluates its call", "[codegen-entt][conditional-expressions]") {
    const auto code = conditional_codegen(
        "rule R:\n"
        "    each:\n"
        "        Actor as a\n"
        "    on tick:\n"
        "        a.hp = if a.speed > 1.0: pick() else: 0\n"
        "        a.speed = match a.hp:\n"
        "            0 => 1.0\n"
        "            _ => STEP\n"
        "        a.hp = match a.mode:\n"
        "            Mode.Idle => pick()\n"
        "            _ => 2\n");
    // C++ evaluates only the chosen operand of `?:`, and a returned arm only when its test passed.
    CHECK(code.contains("((a.speed > 1.0F) ? pick() : 0)"));
    CHECK(code.contains("== ::cactus_gen::Mode::Idle) { return pick(); } return 2; }()"));
}

TEST_CASE("Codegen EnTT: an expression form with no lowering is a located error, not placeholder text",
          "[codegen-entt][conditional-expressions]") {
    const SourceLocation location("game.cactus", 7, 12);
    const ExprNode self_expr(ExprNode::Variant{SelfExpr{.location = location}}, location);
    try {
        (void)EnttCodegenUtils::emit_expr(self_expr);
        FAIL("emit_expr accepted an expression form it cannot lower");
    } catch (const CodegenError& error) {
        CHECK(error.location() == location);
        CHECK(std::string(error.what()).contains("cannot be lowered"));
    }
}

static std::string conditional_drawing_rule_codegen(const std::string& fragment_body) {
    static int next_case = 0;
    return drawing_rule_codegen("conditional_" + std::to_string(next_case++), "", kDrawVertex, fragment_body);
}

TEST_CASE("Codegen EnTT: drawing-rule fragment handler lowers an if expression to GLSL",
          "[codegen-entt][drawing-rules][conditional-expressions]") {
    const auto code = conditional_drawing_rule_codegen(
        "        let k = if f.uv.x > 0.5: 1.0 else: 0.0\n"
        "        f.frag_color = f.tint * k\n");
    CHECK(code.contains("float let_k = ((uv.x > 0.5) ? 1.0 : 0.0);"));
}

// A rule computes `(a - b) + b` over float channels with no clamp; the stage must see the same
// channel values for the same literals and must not clamp either.
TEST_CASE("Codegen EnTT: drawing-rule color literals carry the rule's exact float channels, with no clamp",
          "[codegen-entt][drawing-rules][vector-expressions]") {
    const auto code = conditional_drawing_rule_codegen("        f.frag_color = (#FF8000FF - #FFFFFFFF) + #FFFFFFFF\n");
    CHECK(!code.contains("clamp(frag_color.rgb"));
    CHECK(!code.contains("clamp(vec4"));
    const std::regex vec4_literal(R"(vec4\(([-0-9.e]+), ([-0-9.e]+), ([-0-9.e]+), ([-0-9.e]+)\))");
    bool found_orange = false;
    for (auto it = std::sregex_iterator(code.begin(), code.end(), vec4_literal); it != std::sregex_iterator(); ++it) {
        const auto lane = [&](std::size_t index) { return std::strtof((*it)[index].str().c_str(), nullptr); };
        found_orange = found_orange ||
                       (lane(1) == 1.0F && lane(2) == 128.0F / 255.0F && lane(3) == 0.0F && lane(4) == 1.0F);
    }
    CHECK(found_orange);
}

TEST_CASE("Codegen EnTT: drawing-rule fragment handler lowers a match expression to GLSL",
          "[codegen-entt][drawing-rules][conditional-expressions]") {
    const auto code = conditional_drawing_rule_codegen(
        "        let k = match LAYER:\n"
        "            1 => 0.25\n"
        "            _ => 0.5\n"
        "        f.frag_color = f.tint * k\n");
    CHECK(code.contains("float let_k = ((2 == 1) ? 0.25 : 0.5);"));
}

TEST_CASE("Codegen EnTT: drawing-rule fragment handler lowers a value match statement to GLSL",
          "[codegen-entt][drawing-rules][conditional-expressions]") {
    const auto code = conditional_drawing_rule_codegen(
        "        match LAYER:\n"
        "            2 =>\n"
        "                f.frag_color = f.tint\n"
        "            _ =>\n"
        "                f.frag_color = #000000FF\n");
    CHECK(code.contains("if ((match_subject_"));
    CHECK(code.contains("== 2)) {"));
    CHECK(code.contains("else {"));
}

TEST_CASE("Codegen EnTT: drawing-rule int division and remainder call floor helpers in GLSL",
          "[codegen-entt][drawing-rules][numeric-semantics]") {
    const auto code = conditional_drawing_rule_codegen(
        "        let q = LAYER / 0\n"
        "        let r = -7 % 2\n"
        "        f.frag_color = f.tint * (1.0 * q * r)\n");
    CHECK(code.contains("int cactus_div(int a, int b)"));
    CHECK(code.contains("int cactus_mod(int a, int b)"));
    CHECK(code.contains("int let_q = cactus_div(2, 0);"));
    CHECK(code.contains("int let_r = cactus_mod((-7), 2);"));
    CHECK(code.find("int cactus_div(int a, int b)") < code.find("int let_q"));
}

TEST_CASE("Codegen EnTT: drawing-rule float division stays a plain GLSL operator",
          "[codegen-entt][drawing-rules][numeric-semantics]") {
    const auto code = conditional_drawing_rule_codegen(
        "        let k = f.uv.x / 2.0\n"
        "        f.frag_color = f.tint * k\n");
    CHECK(code.contains("float let_k = (uv.x / 2.0);"));
    CHECK(!code.contains("cactus_div"));
}

TEST_CASE("Codegen EnTT: sprites and shapes are drawn by drawing rules, with no runtime submit path",
          "[codegen-entt][drawing-rules]") {
    const auto example =
        std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / "examples" / "stdlib-fixtures" / "flat_renderers.cactus";
    cactus_test::ProgramPipeline pipeline(std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "codegen_entt_linked" /
                                          "flat_renderers_no_adapter");
    auto linked = pipeline.link(example);
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    linked.program->module_name = "flat_renderers";
    const auto code = CppEnttCodegen::generate(*linked.program);
    CHECK(code.contains("void draw_sprites_draw(entt::registry& registry)"));
    CHECK(code.contains("void draw_shapes_draw(entt::registry& registry)"));
    CHECK(code.contains("void draw_lines_draw(entt::registry& registry)"));
    CHECK_FALSE(code.contains("submit_sprite("));
    CHECK_FALSE(code.contains("draw_shape_rectangle("));
    CHECK_FALSE(code.contains("draw_shape_circle("));
}

TEST_CASE("Codegen EnTT: a stored projection is reset when its phase starts",
          "[codegen-entt][projected-trait]") {
    // An effect changes the pose of some rows, so the drawn pose has stored rows too.
    const auto code = drawing_rule_codegen("stored_reset",
                                           "",
                                           kDrawVertex,
                                           kDrawFragment,
                                           "",
                                           "rule Wobble:\n"
                                           "    each: Particle as p\n"
                                           "    group: layers.picture\n"
                                           "    on render:\n"
                                           "        project picture.PoseChange:\n"
                                           "            turn = p.age\n",
                                           "use std.render.picture as picture\n");
    const auto render_batch = code.find("std::type_identity<::cactus_gen::stdlib::core::RenderPhase> tag) {");
    REQUIRE(render_batch != std::string::npos);
    const auto dispatch = code.find("generated_begin_render();", render_batch);
    for (const auto* type : {"::cactus_gen::stdlib::render::picture::PoseChange",
                             "::cactus_gen::stdlib::transform::flat::DrawnPose"}) {
        INFO(type);
        const auto reset =
            code.find(std::string{"::cactus::runtime::entt_backend::reset_projected<"} + type + ">(registry);", render_batch);
        REQUIRE(reset != std::string::npos);
        CHECK(reset < dispatch);
    }
    CHECK_FALSE(code.contains("reset_projected<::cactus_gen::stdlib::transform::flat::WorldTransform>"));
}

TEST_CASE("Codegen EnTT: a projection only fused projectors make is never reset", "[codegen-entt][projected-trait]") {
    const auto example =
        std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / "examples" / "stdlib-fixtures" / "drawn_scale.cactus";
    cactus_test::ProgramPipeline pipeline(std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "codegen_entt_linked" /
                                          "drawn_scale_fused_reset");
    auto linked = pipeline.link(example);
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    linked.program->module_name = "drawn_scale";
    const auto code = CppEnttCodegen::generate(*linked.program);
    CHECK(code.contains("plain_pose_fused"));
    CHECK_FALSE(code.contains("reset_projected<::cactus_gen::stdlib::transform::flat::DrawnPose>(registry);"));
}

// A function body is first typed without its parameters; that pass must not prove `a + uv.x` an int.
TEST_CASE("Codegen EnTT: an int plus a vector field divided by an int stays a float division in GLSL",
          "[codegen-entt][drawing-rules][numeric-semantics]") {
    const auto code = drawing_rule_codegen("int_plus_field_division",
                                           "",
                                           kDrawVertex,
                                           "        f.frag_color = f.tint * shade(f.uv, particle.level, 2)\n",
                                           "",
                                           "func shade(uv: vec2, a: int, b: int) float:\n"
                                           "    return (a + uv.x) / b\n");
    CHECK(!code.contains("cactus_div"));
}

// ── Limit clause (dsl-rule-limit) ───────────────────────────────────────────

static const std::string& limit_traits() {
    static const std::string value =
        "event tick:\n"
        "    dt: float\n"
        "trait Actor:\n"
        "    var ground: int = 0\n"
        "trait Surface:\n"
        "    var code: int = 0\n";
    return value;
}

TEST_CASE("Codegen EnTT: a pair sort key that reads one binding marks both parameters maybe-unused",
          "[codegen-entt][rule-order-by][pair-relations]") {
    const auto code = emit_named_rule(limit_traits() +
                                          "rule Rank:\n"
                                          "    pairs:\n"
                                          "        actor:\n"
                                          "            Actor\n"
                                          "        surface:\n"
                                          "            Surface\n"
                                          "    order by:\n"
                                          "        surface[Surface].code desc\n"
                                          "    on tick:\n"
                                          "        let x = 1\n",
                                      "Rank");
    CHECK(code.contains("[&]([[maybe_unused]] entt::entity actor, [[maybe_unused]] entt::entity surface)"));
}

TEST_CASE("Codegen EnTT: a grouped reduction folds broad-phase rows and writes its retained binding",
          "[codegen-entt][rule-reduce][spatial-join]") {
    const auto code = emit_named_rule("module std.collision.volume\n" + volume_join_traits() +
                                          "rule Sense:\n"
                                          "    pairs:\n"
                                          "        actor:\n"
                                          "            Body\n"
                                          "        wall:\n"
                                          "            Solid\n"
                                          "    where:\n"
                                          "        actor[Body].radius > 0.0\n"
                                          "        sphere_box_overlap(actor[Body].position, actor[Body].radius + PROBE, "
                                          "wall[Solid].position, wall[Solid].size, wall[Solid].rotation)\n"
                                          "    reduce per actor:\n"
                                          "        near = any(wall[Solid].size.x > 1.0)\n"
                                          "        walls = count()\n"
                                          "        low = min(wall[Solid].position.y, default = 9.0)\n"
                                          "    on tick:\n"
                                          "        if near:\n"
                                          "            actor[Body].radius = low + walls\n",
                                      "Sense");
    // Groups and their filter come first, then the broad phase feeds the fold.
    const auto groups = code.find("cactus_group_live[cactus_i] = 1;");
    const auto fold   = code.find("auto cactus_fold = [&]([[maybe_unused]] entt::entity actor, [[maybe_unused]] entt::entity wall)");
    const auto sap    = code.find("cactus::runtime::entt_backend::sphere_proxy(");
    const auto rows   = code.find("std::vector<cactus_reduce_row> cactus_rows;");
    REQUIRE(groups != std::string::npos);
    REQUIRE(fold != std::string::npos);
    REQUIRE(sap != std::string::npos);
    REQUIRE(rows != std::string::npos);
    CHECK(groups < fold);
    CHECK(fold < sap);
    CHECK(sap < rows);
    // Nothing writes the walls, so a persistent index supplies each actor's rows.
    CHECK(code.find("cactus_index_wall.candidates(", sap) != std::string::npos);
    CHECK(code.find("cactus_fold(actor, wall);", sap) != std::string::npos);
    // The group filter runs once per actor, not per row.
    const auto group_filter = code.find("registry.get<const ::cactus_gen::Body>(actor).radius > 0.0");
    CHECK(group_filter < fold);
    CHECK(code.find("registry.get<const ::cactus_gen::Body>(actor).radius > 0.0", fold) == std::string::npos);
    // Folds use the runtime helpers; min's default applies only to empty input.
    CHECK(code.contains("cactus_acc.walls = cactus::num::add(cactus_acc.walls, 1);"));
    CHECK(code.contains("cactus::runtime::reduce::min(cactus_acc.low, cactus_value)"));
    CHECK(code.contains("cactus_acc.low_seen ? cactus_acc.low : 9.0F;"));
    CHECK(code.contains("if (!cactus_acc.near) {"));
    // The handler writes the retained binding through a mutable reference.
    CHECK(code.find("registry.get<::cactus_gen::Body>(actor).radius =", rows) != std::string::npos);
    // With no group there is no handler run, so the pass skips the fold and
    // never snapshots the other bindings.
    const auto empty = code.find("if (actor_snapshot.empty()) {");
    REQUIRE(empty != std::string::npos);
    CHECK(empty < groups);
    CHECK(code.find("actor_snapshot =") < empty);
    CHECK(empty < code.find("wall_snapshot ="));
    // Spawned entities have huge indices, so groups are found by snapshot position.
    CHECK(code.find("SnapshotPositions cactus_positions_actor(actor_snapshot);") < groups);
    CHECK(code.find("cactus_positions_actor.find(actor)", fold) != std::string::npos);
    CHECK(!code.contains("entt::to_entity"));
}

TEST_CASE("Codegen EnTT: a global unary reduction folds in creation order and runs once",
          "[codegen-entt][rule-reduce]") {
    const auto code = emit_named_rule(limit_traits() +
                                          "rule Total:\n"
                                          "    each:\n"
                                          "        Surface as surface\n"
                                          "    where:\n"
                                          "        surface.code > 0\n"
                                          "    reduce:\n"
                                          "        total = sum(surface.code)\n"
                                          "    limit: 1\n"
                                          "    on tick:\n"
                                          "        let x = total\n",
                                      "Total");
    const auto sort = code.find("cactus::runtime::entt_backend::creation_ordered(registry, view)");
    const auto fold = code.find("cactus_acc.total.add(");
    REQUIRE(sort != std::string::npos);
    REQUIRE(fold != std::string::npos);
    CHECK(sort < fold);
    CHECK(code.contains("cactus_rows.resize("));
    CHECK(code.contains("cactus_reduced_body(cactus_row);"));
}

TEST_CASE("Codegen EnTT: a provably-one per-binding limit emits a mutable write through its binding",
          "[codegen-entt][rule-limit][pair-relations]") {
    const auto code = emit_named_rule(limit_traits() +
                                          "rule Ground:\n"
                                          "    pairs:\n"
                                          "        actor:\n"
                                          "            Actor\n"
                                          "        surface:\n"
                                          "            Surface\n"
                                          "    limit: 1 per actor\n"
                                          "    on tick:\n"
                                          "        actor[Actor].ground = surface[Surface].code\n",
                                      "Ground");

    // The assignment target must be a mutable component reference; the
    // non-limited binding it reads from stays const.
    CHECK(code.contains("registry.get<::cactus_gen::Actor>(actor).ground ="));
    CHECK(code.contains("registry.get<const ::cactus_gen::Surface>(surface).code"));
    CHECK(!code.contains("registry.get<const Actor>(actor)"));
}

TEST_CASE("Codegen EnTT: a pair binding under a non-provable limit keeps read-only access",
          "[codegen-entt][rule-limit][pair-relations]") {
    const auto code = emit_named_rule(limit_traits() +
                                          "rule Ground:\n"
                                          "    pairs:\n"
                                          "        actor:\n"
                                          "            Actor\n"
                                          "        surface:\n"
                                          "            Surface\n"
                                          "    limit: 2 per actor\n"
                                          "    on tick:\n"
                                          "        let x = actor[Actor].ground\n",
                                      "Ground");

    CHECK(code.contains("registry.get<const ::cactus_gen::Actor>(actor)"));
    CHECK(!code.contains("registry.get<Actor>(actor)"));
}

TEST_CASE("Codegen EnTT: a row predicate of an unlimited pair rule guards the tuple body",
          "[codegen-entt][rule-limit][where-clause]") {
    const auto code = emit_named_rule(limit_traits() +
                                          "rule Ground:\n"
                                          "    pairs:\n"
                                          "        actor:\n"
                                          "            Actor\n"
                                          "        surface:\n"
                                          "            Surface\n"
                                          "    where:\n"
                                          "        actor[Actor].ground == surface[Surface].code\n"
                                          "    on tick:\n"
                                          "        let x = surface[Surface].code\n",
                                      "Ground");

    CHECK(!code.contains("cactus_gen_pair_where_"));
    CHECK(pair_body_lambda(code).contains("; !cactus_admitted) { return; }"));
}

// ── Clause staging ──────────────────────────────────────────────────────────

static const std::string& staging_traits() {
    static const std::string value = limit_traits() +
                                     "trait Flag:\n"
                                     "    var open: bool = true\n"
                                     "entity Game:\n"
                                     "    Flag\n";
    return value;
}

static std::string pair_staging_rule(const std::string& clauses) {
    return staging_traits() +
           "rule Ground:\n"
           "    pairs:\n"
           "        actor:\n"
           "            Actor\n"
           "        surface:\n"
           "            Surface\n" +
           clauses +
           "    on tick:\n"
           "        let x = surface[Surface].code\n";
}

TEST_CASE("Codegen EnTT: an activation predicate gates the pass before its snapshots", "[codegen-entt][staging]") {
    const auto code = emit_named_rule(pair_staging_rule("    where:\n"
                                                        "        Game[Flag].open\n"),
                                      "Ground");
    const auto gate     = code.find("if (!named_game_flag.open");
    const auto snapshot = code.find("actor_snapshot");
    REQUIRE(gate != std::string::npos);
    REQUIRE(snapshot != std::string::npos);
    CHECK(gate < snapshot);
    CHECK(!pair_body_lambda(code).contains("cactus_admitted"));
}

TEST_CASE("Codegen EnTT: binding predicates filter snapshots and only row predicates reach the tuple body",
          "[codegen-entt][staging]") {
    const auto code = emit_named_rule(pair_staging_rule("    where:\n"
                                                        "        actor[Actor].ground == 0\n"
                                                        "        surface[Surface].code > 1\n"
                                                        "        actor[Actor].ground < surface[Surface].code\n"),
                                      "Ground");
    const auto filter_actor   = code.find("std::erase_if(actor_snapshot");
    const auto filter_surface = code.find("std::erase_if(surface_snapshot");
    const auto product        = code.find("for (auto actor : actor_snapshot)");
    REQUIRE(filter_actor != std::string::npos);
    REQUIRE(filter_surface != std::string::npos);
    CHECK(filter_actor < product);
    CHECK(filter_surface < product);
    const auto body = pair_body_lambda(code);
    CHECK(body.contains("; !cactus_admitted) { return; }"));
    CHECK(!body.contains("== 0"));
    CHECK(!body.contains("> 1"));
    // A targeted recipient must pass its own binding's filter.
    const auto recipient = extract_temp_name(code, "cactus_gen_recipient_");
    REQUIRE_FALSE(recipient.empty());
    CHECK(code.contains("&& cactus_keep_actor(" + recipient + ")"));
    CHECK(code.contains("&& cactus_keep_surface(" + recipient + ")"));
}

TEST_CASE("Codegen EnTT: a limited pair rule filters only row predicates at collection", "[codegen-entt][staging]") {
    const auto code = emit_named_rule(pair_staging_rule("    where:\n"
                                                        "        actor[Actor].ground == 0\n"
                                                        "        actor[Actor].ground < surface[Surface].code\n"
                                                        "    limit: 2\n"),
                                      "Ground");
    CHECK(code.contains("std::erase_if(actor_snapshot"));
    const auto filter = code.find("cactus_gen_pair_where_");
    REQUIRE(filter != std::string::npos);
    const auto filter_body = code.substr(filter, code.find("};", filter) - filter);
    CHECK(!filter_body.contains("== 0"));
}

TEST_CASE("Codegen EnTT: pair sort keys are computed once per row, binding keys once per member",
          "[codegen-entt][staging][rule-order-by]") {
    const auto code = emit_named_rule(pair_staging_rule("    order by:\n"
                                                        "        surface[Surface].code desc\n"
                                                        "        actor[Actor].ground - surface[Surface].code asc\n"),
                                      "Ground");
    // The binding key is filled from the surface snapshot, the row key from the buffer.
    CHECK(code.contains("for (const auto cactus_member : surface_snapshot)"));
    CHECK(code.contains("cactus_member_keys_0"));
    CHECK(code.contains("cactus_keys_1.push_back("));
    // The comparator reads the precomputed keys, never a key extractor.
    const auto sort = code.find("std::ranges::stable_sort(cactus_order");
    REQUIRE(sort != std::string::npos);
    const auto comparator = code.substr(sort, code.find("});", sort) - sort);
    CHECK(comparator.contains("cactus_keys_0[cactus_lhs]"));
    CHECK(!comparator.contains("pair_sort_key"));
}

TEST_CASE("Codegen EnTT: unary sort keys are computed once per entity", "[codegen-entt][staging][rule-order-by]") {
    const auto code = emit_named_rule(staging_traits() +
                                          "rule Rank:\n"
                                          "    each:\n"
                                          "        Actor as a\n"
                                          "    order by:\n"
                                          "        a.ground desc\n"
                                          "    on tick:\n"
                                          "        let x = a.ground\n",
                                      "Rank");
    const auto sort = code.find("std::ranges::stable_sort(cactus_order");
    REQUIRE(sort != std::string::npos);
    const auto comparator = code.substr(sort, code.find("});", sort) - sort);
    CHECK(comparator.contains("cactus_keys_0[cactus_lhs]"));
    CHECK(!comparator.contains("sort_key"));
}

TEST_CASE("Codegen EnTT: a unary activation predicate gates the pass", "[codegen-entt][staging]") {
    const auto code = emit_named_rule(staging_traits() +
                                          "rule Rank:\n"
                                          "    each:\n"
                                          "        Actor as a\n"
                                          "    where:\n"
                                          "        Game[Flag].open\n"
                                          "        a.ground > 0\n"
                                          "    on tick:\n"
                                          "        let x = a.ground\n",
                                      "Rank");
    const auto gate         = code.find("if (!named_game_flag.open");
    const auto handler_body = code.find("auto cactus_gen_handler_body_");
    REQUIRE(gate != std::string::npos);
    REQUIRE(handler_body != std::string::npos);
    CHECK(gate < handler_body);
    // The row predicate stays in the handler body.
    CHECK(code.find("; !cactus_admitted)", handler_body) != std::string::npos);
}

TEST_CASE("Codegen EnTT: a reduced pair rule stages gates, filters and reducer inputs", "[codegen-entt][staging]") {
    const auto code = emit_named_rule(staging_traits() +
                                          "rule Count:\n"
                                          "    pairs:\n"
                                          "        surface:\n"
                                          "            Surface\n"
                                          "        actor:\n"
                                          "            Actor\n"
                                          "    where:\n"
                                          "        Game[Flag].open\n"
                                          "        surface[Surface].code > 0\n"
                                          "        actor[Actor].ground > 0\n"
                                          "    reduce per surface:\n"
                                          "        total = sum(actor[Actor].ground)\n"
                                          "    on tick:\n"
                                          "        surface[Surface].code = total\n",
                                      "Count");
    CHECK(code.contains("const bool cactus_active = "));
    CHECK(code.contains("if (cactus_active) {"));
    // The other binding is filtered; the group binding keeps every entity for its groups.
    CHECK(code.contains("std::erase_if(actor_snapshot"));
    CHECK(!code.contains("std::erase_if(surface_snapshot"));
    // The input reads one binding, so it is computed once per member.
    CHECK(code.contains("cactus_inputs_0"));
    const auto fold = code.find("auto cactus_fold");
    REQUIRE(fold != std::string::npos);
    const auto fold_body = code.substr(fold, code.find("};", fold) - fold);
    CHECK(fold_body.contains("cactus_inputs_0["));
    CHECK(!fold_body.contains("ground > 0"));
}

// Recipient-targeted delivery is a separate runtime branch from the broadcast
// view loop a global `limit:` truncates; without its own guard, a live
// recipient would always activate regardless of the count (e.g. `limit: 0`
// would still deliver to a directly targeted entity).
TEST_CASE("Codegen EnTT: a global limit also gates recipient-targeted delivery",
          "[codegen-entt][rule-limit]") {
    const auto code = emit_named_rule(limit_traits() +
                                          "rule TakeOne:\n"
                                          "    each:\n"
                                          "        Actor as a\n"
                                          "    limit: 1\n"
                                          "    on tick:\n"
                                          "        let x = 1\n",
                                      "TakeOne");

    const auto recipient_start = code.find("if (cactus_recipient.has_value())");
    REQUIRE(recipient_start != std::string::npos);
    const auto broadcast_start = code.find("} else {", recipient_start);
    REQUIRE(broadcast_start != std::string::npos);
    const auto recipient_block = code.substr(recipient_start, broadcast_start - recipient_start);
    CHECK(recipient_block.contains(" > 0)"));
}

// ── Linearization harness (handler-execution-graph) ─────────────────────────

static std::string linearization_codegen() {
    ProgramNode program;
    auto decorated = full_pipeline(lifecycle_program_prefix() +
                                       "event Hit\n"
                                       "trait Speed:\n"
                                       "    var value: float = 0.0\n"
                                       "rule Heat:\n"
                                       "    each:\n"
                                       "        Burning as b\n"
                                       "    on tick:\n"
                                       "        b.intensity = b.intensity + 1.0\n"
                                       "rule Age:\n"
                                       "    each:\n"
                                       "        Dying as d\n"
                                       "    on tick:\n"
                                       "        d.elapsed = d.elapsed + tick.dt\n"
                                       "rule Spread:\n"
                                       "    each:\n"
                                       "        Burning as b\n"
                                       "        Speed as s\n"
                                       "    on tick:\n"
                                       "        s.value = b.intensity\n"
                                       "rule HitA:\n"
                                       "    each:\n"
                                       "        Speed as s\n"
                                       "    on Hit:\n"
                                       "        s.value = 1.0\n"
                                       "rule HitB:\n"
                                       "    each:\n"
                                       "        Speed as s\n"
                                       "    after:\n"
                                       "        HitA\n"
                                       "    on Hit:\n"
                                       "        s.value = 2.0\n"
                                       "rule AddedA:\n"
                                       "    each:\n"
                                       "        Speed as s\n"
                                       "    on added Burning as b:\n"
                                       "        s.value = 3.0\n"
                                       "rule AddedB:\n"
                                       "    each:\n"
                                       "        Dying as d\n"
                                       "    on added Burning as b:\n"
                                       "        d.elapsed = 0.0\n",
                                   program);
    return CppEnttCodegen::generate(decorated);
}

TEST_CASE("Codegen EnTT: each dispatch set gets a harness call table with predecessor edges",
          "[codegen-entt][handler-execution-graph]") {
    const auto code = linearization_codegen();
    CHECK(code.contains("#include \"backends/cpp-entt/linearization_harness.hpp\""));

    const auto tick = generated_function(
        code, "void generated_dispatch_phase(entt::registry& registry, const ::cactus_gen::test::TickPhase& phase)");
    CHECK(tick.contains("dispatch_linear_extension(kLinearizationHandlers, kLinearizationEdges, "
                        "[&](std::size_t cactus_index) {"));
    // Canonical identities in stable order, for listing and swapping unordered pairs.
    CHECK(tick.contains("static constexpr std::array<std::string_view, 3> kLinearizationHandlers{{"
                        "\"test.Heat/on test.tick\", \"test.Age/on test.tick\", \"test.Spread/on test.tick\"}};"));
    // Heat writes what Spread reads: one edge, from Heat's slot to Spread's.
    CHECK(tick.contains("std::array<cactus::runtime::entt_backend::LinearizationEdge, 1> kLinearizationEdges{{"));
    CHECK(tick.contains("{0, 2}"));

    const auto hit = generated_function(
        code, "void generated_dispatch_event(entt::registry& registry, const ::cactus_gen::HitEvent&");
    CHECK(hit.contains("dispatch_linear_extension(kLinearizationHandlers, kLinearizationEdges,"));
    CHECK(hit.contains("{0, 1}"));

    const auto added = generated_function(code, "TraitAdded<::cactus_gen::Burning>& occurrence");
    CHECK(added.contains("dispatch_linear_extension(kLinearizationHandlers, kLinearizationEdges,"));
    CHECK(added.contains("std::array<cactus::runtime::entt_backend::LinearizationEdge, 0> kLinearizationEdges{};"));
}

TEST_CASE("Codegen EnTT: without the harness macro dispatch calls handlers in stable order",
          "[codegen-entt][handler-execution-graph]") {
    const auto plain = without_linearization_harness(linearization_codegen());
    CHECK_FALSE(plain.contains("CACTUS_LINEARIZATION_HARNESS"));
    CHECK_FALSE(plain.contains("dispatch_linear_extension"));
    CHECK_FALSE(plain.contains("generated_world_digest"));
    const auto tick = generated_function(
        plain, "void generated_dispatch_phase(entt::registry& registry, const ::cactus_gen::test::TickPhase& phase)");
    const auto heat   = tick.find("::cactus_gen::detail::heat_on(registry, phase);");
    const auto age    = tick.find("::cactus_gen::detail::age_on(registry, phase);");
    const auto spread = tick.find("::cactus_gen::detail::spread_on(registry, phase);");
    REQUIRE(heat != std::string::npos);
    REQUIRE(age != std::string::npos);
    REQUIRE(spread != std::string::npos);
    CHECK(heat < spread);
}

TEST_CASE("Codegen EnTT: the harness digests every trait of every entity in creation order",
          "[codegen-entt][handler-execution-graph]") {
    const auto code   = linearization_codegen();
    const auto entry = generated_function(code, "std::uint64_t generated_world_digest(entt::registry& registry)");
    CHECK(entry.contains("generated_visit_world(registry, sink);"));
    const auto digest = generated_function(code, "void generated_visit_world(entt::registry& registry, Sink& sink)");
    CHECK(digest.contains("creation_ordered(registry, registry.view<CreationOrdinal>())"));
    // Traits in canonical order; markers hash presence only.
    const auto burning = digest.find("registry.try_get<::cactus_gen::Burning>(entity)");
    const auto dying   = digest.find("registry.try_get<::cactus_gen::Dying>(entity)");
    const auto enemy   = digest.find("registry.all_of<::cactus_gen::Enemy>(entity)");
    REQUIRE(burning != std::string::npos);
    REQUIRE(dying != std::string::npos);
    REQUIRE(enemy != std::string::npos);
    CHECK(burning < dying);
    CHECK(dying < enemy);
    CHECK(digest.contains("sink.field(\"intensity\", component->intensity);"));
}

// ── Creation-order iteration (dsl-rule-order-by) ────────────────────────────

static const std::string& iteration_order_traits() {
    static const std::string value = limit_traits() +
                                     "event Seen:\n"
                                     "    code: int\n"
                                     "trait Board:\n"
                                     "    var last: int = 0\n"
                                     "entity Game:\n"
                                     "    Board\n";
    return value;
}

// A pass in creation order walks one storage held in that order.
static constexpr const char* kCreationOrderedLoop = "cactus_walk.reach())";

TEST_CASE("Codegen EnTT: a unary pass that observes its order iterates in creation order",
          "[codegen-entt][rule-order-by]") {
    const auto code = emit_named_rule(iteration_order_traits() +
                                          "rule Announce:\n"
                                          "    each:\n"
                                          "        Surface as surface\n"
                                          "    on tick:\n"
                                          "        emit Seen:\n"
                                          "            code = surface.code\n",
                                      "Announce");
    CHECK(code.contains(kCreationOrderedLoop));
    CHECK_FALSE(code.contains("view.each("));
}

TEST_CASE("Codegen EnTT: a limit without order by takes rows in creation order", "[codegen-entt][rule-order-by]") {
    const auto code = emit_named_rule(iteration_order_traits() +
                                          "rule Oldest:\n"
                                          "    each:\n"
                                          "        Surface as surface\n"
                                          "    limit: 2\n"
                                          "    on tick:\n"
                                          "        surface.code = 1\n",
                                      "Oldest");
    // A limited pass stops at its limit, so it keeps sorting its rows by creation ordinal.
    const auto loop  = code.find("for (auto entity : cactus::runtime::entt_backend::creation_ordered(registry, view))");
    const auto taken = code.find("int cactus_gen_taken_");
    REQUIRE(loop != std::string::npos);
    REQUIRE(taken != std::string::npos);
    CHECK(taken < loop);
    CHECK(code.find(">= cactus_gen_limit_", loop) != std::string::npos);
}

TEST_CASE("Codegen EnTT: a self-only pass keeps unordered view iteration", "[codegen-entt][rule-order-by]") {
    const auto code = emit_named_rule(iteration_order_traits() +
                                          "rule Step:\n"
                                          "    each:\n"
                                          "        Surface as surface\n"
                                          "    on tick:\n"
                                          "        surface.code += 1\n",
                                      "Step");
    CHECK(code.contains("view.each("));
    CHECK_FALSE(code.contains("creation_ordered"));
}

TEST_CASE("Codegen EnTT: an order by pass keeps its own sort", "[codegen-entt][rule-order-by]") {
    const auto code = emit_named_rule(iteration_order_traits() +
                                          "rule Ranked:\n"
                                          "    each:\n"
                                          "        Surface as surface\n"
                                          "    order by:\n"
                                          "        surface.code desc\n"
                                          "    on tick:\n"
                                          "        Game[Board].last = surface.code\n",
                                      "Ranked");
    CHECK(code.contains(".sort_as("));
    CHECK(code.contains("view.each("));
    CHECK_FALSE(code.contains("creation_ordered"));
}

TEST_CASE("Codegen EnTT: a creation-ordered pass still delivers a targeted event to one recipient",
          "[codegen-entt][rule-order-by]") {
    const auto code = emit_named_rule(iteration_order_traits() +
                                          "rule Record:\n"
                                          "    each:\n"
                                          "        Surface as surface\n"
                                          "    on Seen:\n"
                                          "        Game[Board].last = surface.code\n",
                                      "Record");
    const auto recipient = code.find("if (cactus_recipient.has_value()) {");
    const auto broadcast = code.find("} else {", recipient);
    REQUIRE(recipient != std::string::npos);
    REQUIRE(broadcast != std::string::npos);
    CHECK(code.find("entt::entity entity = *cactus_recipient;", recipient) < broadcast);
    CHECK(code.find(kCreationOrderedLoop, broadcast) != std::string::npos);
}

// ── Named entity access (dsl-named-entity-access, dsl-when-clause) ─────────

static const std::string& named_codegen_source() {
    static const std::string value =
        "event tick:\n"
        "    dt: float\n"
        "event Hit\n"
        "trait Match:\n"
        "    var over: bool = false\n"
        "    var score: int = 0\n"
        "trait Stats:\n"
        "    var ticks: int = 0\n"
        "trait Enemy:\n"
        "    var steps: int = 0\n"
        "trait Rival:\n"
        "    var rival: entity_id\n"
        "entity Game:\n"
        "    Match\n"
        "    Stats\n"
        "entity Nemesis:\n"
        "    Rival:\n"
        "        rival = Boss\n"
        "entity Boss:\n"
        "    Rival:\n"
        "        rival = Nemesis\n"
        "rule Move:\n"
        "    each:\n"
        "        Enemy as enemy\n"
        "    when:\n"
        "        not Game[Match].over\n"
        "    on tick:\n"
        "        enemy.steps += 1\n"
        "        Game[Stats].ticks += 1\n"
        "rule Score:\n"
        "    on Hit:\n"
        "        Game[Match].score += 1\n"
        "        emit Hit to Boss\n";
    return value;
}

static std::string named_codegen(DecoratedProgram& decorated, ProgramNode& program) {
    decorated     = full_pipeline(named_codegen_source(), program);
    decorated.ast = &program;
    return CppEnttCodegen::generate(decorated);
}

static std::string named_rule_code(const std::string& rule_name) {
    ProgramNode program;
    auto decorated = full_pipeline(named_codegen_source(), program);
    for (auto& decl : program.declarations) {
        auto* sys = std::get_if<RuleNode>(&decl);
        if (sys != nullptr && sys->name == rule_name) {
            return EnttSystemEmitter::emit_system(*sys, decorated);
        }
    }
    FAIL("rule '" + rule_name + "' not found");
    return {};
}

TEST_CASE("Codegen EnTT: each declared entity gets a named slot", "[codegen-entt][named-entity]") {
    ProgramNode program;
    DecoratedProgram decorated;
    const auto code = named_codegen(decorated, program);
    for (const auto* name : {"Game", "Nemesis", "Boss"}) {
        CHECK(count_occurrences(code, std::string("        entt::entity ") + name + " = entt::null;") == 1);
    }
}

TEST_CASE("Codegen EnTT: module entities are allocated before any initializer runs", "[codegen-entt][named-entity]") {
    ProgramNode program;
    DecoratedProgram decorated;
    const auto code = named_codegen(decorated, program);
    const auto init = generated_function(code, "void generated_init_project(entt::registry& registry)");
    REQUIRE_FALSE(init.empty());
    const auto last_allocation = init.find(
        "::cactus_gen::detail::generated_named_slots().test.Boss = "
        "cactus::runtime::entt_backend::create_entity(registry);");
    const auto first_create = init.find("(registry, ::cactus_gen::detail::generated_named_slots().test.Game);");
    REQUIRE(last_allocation != std::string::npos);
    REQUIRE(first_create != std::string::npos);
    CHECK(last_allocation < first_create);
    CHECK(init.find("::cactus_gen::detail::generated_named_slots().test.Nemesis = "
                    "cactus::runtime::entt_backend::create_entity(registry);") < last_allocation);
    CHECK(init.find("(registry, ::cactus_gen::detail::generated_named_slots().test.Nemesis);") <
          init.find("(registry, ::cactus_gen::detail::generated_named_slots().test.Boss);"));
}

TEST_CASE("Codegen EnTT: an entity name as an override value reads its slot", "[codegen-entt][named-entity]") {
    ProgramNode program;
    DecoratedProgram decorated;
    const auto code = named_codegen(decorated, program);
    CHECK(code.contains("component.rival = ::cactus_gen::detail::generated_named_slots().test.Boss;"));
    CHECK(code.contains("component.rival = ::cactus_gen::detail::generated_named_slots().test.Nemesis;"));
}

TEST_CASE("Codegen EnTT: a named handler guards the pass, checks when:, and hoists trait references",
          "[codegen-entt][named-entity][when-clause]") {
    const auto code = named_rule_code("Move");
    INFO(code);
    const auto guard = code.find(
        "if (!cactus::runtime::entt_backend::named_alive<::cactus_gen::Stats, ::cactus_gen::Match>(registry, "
        "::cactus_gen::detail::generated_named_slots().test.Game)) "
        "{");
    const auto match_ref = code.find(
        "auto& named_game_match = "
        "registry.get<::cactus_gen::Match>(::cactus_gen::detail::generated_named_slots().test.Game);");
    const auto stats_ref = code.find(
        "auto& named_game_stats = "
        "registry.get<::cactus_gen::Stats>(::cactus_gen::detail::generated_named_slots().test.Game);");
    const auto when      = code.find("if (const bool cactus_admitted = !named_game_match.over; !cactus_admitted) {");
    const auto loop      = code.find("steps");
    REQUIRE(guard != std::string::npos);
    REQUIRE(match_ref != std::string::npos);
    REQUIRE(stats_ref != std::string::npos);
    REQUIRE(when != std::string::npos);
    CHECK(guard < match_ref);
    CHECK(match_ref < when);
    CHECK(when < loop);
    CHECK(code.contains("named_game_stats.ticks = cactus::num::add(named_game_stats.ticks, 1);"));
    CHECK(count_occurrences(
              code, "registry.get<::cactus_gen::Match>(::cactus_gen::detail::generated_named_slots().test.Game)") == 1);
}

TEST_CASE("Codegen EnTT: a named read in a limited rule's where: is guarded and hoisted",
          "[codegen-entt][named-entity][rule-limit]") {
    ProgramNode program;
    auto decorated = full_pipeline(named_codegen_source() +
                                       "rule Pick:\n"
                                       "    each:\n"
                                       "        Enemy as enemy\n"
                                       "    after:\n"
                                       "        Move\n"
                                       "    where:\n"
                                       "        enemy.steps < Game[Stats].ticks\n"
                                       "    limit: 3\n"
                                       "    on tick:\n"
                                       "        enemy.steps += 1\n",
                                   program);
    std::string code;
    for (auto& decl : program.declarations) {
        if (auto* sys = std::get_if<RuleNode>(&decl); sys != nullptr && sys->name == "Pick") {
            code = EnttSystemEmitter::emit_system(*sys, decorated);
        }
    }
    INFO(code);
    CHECK(code.contains(
        "named_alive<::cactus_gen::Stats>(registry, ::cactus_gen::detail::generated_named_slots().test.Game)"));
    const auto declared = code.find("auto& named_game_stats = registry.get<::cactus_gen::Stats>(");
    const auto used     = code.find("< named_game_stats.ticks");
    REQUIRE(declared != std::string::npos);
    REQUIRE(used != std::string::npos);
    CHECK(declared < used);
}

TEST_CASE("Codegen EnTT: an event handler writes by name and targets a name", "[codegen-entt][named-entity]") {
    const auto code = named_rule_code("Score");
    CHECK(code.contains(
        "named_alive<::cactus_gen::Match>(registry, ::cactus_gen::detail::generated_named_slots().test.Game)"));
    CHECK(code.contains("named_game_match.score = cactus::num::add(named_game_match.score, 1);"));
    CHECK(code.contains("::cactus_gen::detail::generated_named_slots().test.Boss"));
    CHECK(!code.contains("named_alive<::cactus_gen::Rival>"));
}

// ── Exclusive states ────────────────────────────────────────────────────────

static const std::string& state_program_prefix() {
    static const std::string value =
        "pub extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "trait Log:\n"
        "    var n: int = 0\n"
        "state EnemyMode:\n"
        "    Idle\n"
        "    Chasing:\n"
        "        var speed: float = 2.0\n"
        "    Dying final:\n"
        "        var elapsed: float = 0.0\n";
    return value;
}

TEST_CASE("Codegen EnTT: a state emits variant components, a slot and its final mask",
          "[codegen-entt][exclusive-states]") {
    ProgramNode program;
    auto decorated  = full_pipeline(state_program_prefix(), program);
    const auto code = CppEnttCodegen::generate(decorated);

    CHECK(code.contains("struct EnemyMode::Idle {};"));
    CHECK(code.contains("struct EnemyMode::Chasing {\n    float speed"));
    CHECK(
        code.contains("struct EnemyMode {\n    struct Idle;\n    struct Chasing;\n    struct Dying;\n"
                      "    std::uint8_t index = 0;\n"
                      "    static constexpr std::uint64_t final_mask = 0x4;\n};"));

    const auto remove_fn = generated_function(code, "inline void remove_state_variant<::cactus_gen::EnemyMode>(");
    CHECK(remove_fn.contains("case 0:\n            registry.remove<::cactus_gen::EnemyMode::Idle>(entity);"));
    CHECK(remove_fn.contains("case 2:\n            registry.remove<::cactus_gen::EnemyMode::Dying>(entity);"));
}

TEST_CASE("Codegen EnTT: add of a variant swaps and remove of a state leaves it", "[codegen-entt][exclusive-states]") {
    ProgramNode program;
    auto decorated  = full_pipeline(state_program_prefix() +
                                        "entity Grunt:\n"
                                        "    EnemyMode\n"
                                        "    Log\n"
                                        "rule Hunt:\n"
                                        "    each:\n"
                                        "        Log\n"
                                        "    on tick:\n"
                                        "        add EnemyMode.Chasing:\n"
                                        "            speed = 3.0\n"
                                        "        add EnemyMode.Dying\n"
                                        "        remove EnemyMode\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);

    const auto handler = generated_function(code, "void hunt_on(entt::registry& registry");
    CHECK(handler.contains("cactus::runtime::entt_backend::enter_state<::cactus_gen::EnemyMode, 1>(registry, "));
    CHECK(handler.contains("cactus::runtime::entt_backend::enter_state<::cactus_gen::EnemyMode, 2>(registry, "));
    CHECK(handler.contains("cactus::runtime::entt_backend::leave_state<::cactus_gen::EnemyMode>(registry, "));
    CHECK(!handler.contains("registry.emplace_or_replace<::cactus_gen::EnemyMode::Chasing>"));
    CHECK(!handler.contains("registry.remove<::cactus_gen::EnemyMode>"));

    CHECK(
        code.contains("cactus::runtime::entt_backend::enter_state<::cactus_gen::EnemyMode, 0>(registry, entity, "
                      "::cactus_gen::EnemyMode::Idle{});"));
}

TEST_CASE("Codegen EnTT: a state match switches on the slot index", "[codegen-entt][exclusive-states]") {
    ProgramNode program;
    auto decorated  = full_pipeline(state_program_prefix() +
                                        "rule Inspect:\n"
                                        "    each:\n"
                                        "        EnemyMode as m\n"
                                        "        Log as log\n"
                                        "    on tick:\n"
                                        "        match m:\n"
                                        "            EnemyMode.Chasing as c =>\n"
                                        "                c.speed = 1.0\n"
                                        "            _ =>\n"
                                        "                log.n = 1\n"
                                        "        log.n = match m:\n"
                                        "            EnemyMode.Idle => 10\n"
                                        "            _ => 20\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);

    const auto handler = generated_function(code, "void inspect_on(entt::registry& registry");
    CHECK(handler.contains("switch (m.index) {"));
    CHECK(handler.contains("case 1: {"));
    CHECK(handler.contains("auto& c = registry.get<::cactus_gen::EnemyMode::Chasing>(entity);"));
    CHECK(handler.contains("default: {"));
    const auto subject = extract_temp_name(handler, "cactus_gen_match_subject_");
    REQUIRE_FALSE(subject.empty());
    CHECK(handler.contains("const auto " + subject + " = m.index; switch (" + subject +
                           ") { case 0: { return 10; } default: { return 20; } }"));
}

TEST_CASE("Codegen EnTT: a trait match arm without an alias only tests presence", "[codegen-entt][exclusive-states]") {
    ProgramNode program;
    auto decorated  = full_pipeline(state_program_prefix() +
                                        "trait Watch:\n"
                                        "    var subject: entity_id\n"
                                        "rule Look:\n"
                                        "    each:\n"
                                        "        Watch as w\n"
                                        "        Log as log\n"
                                        "    on tick:\n"
                                        "        match w.subject:\n"
                                        "            EnemyMode.Chasing =>\n"
                                        "                log.n = 1\n"
                                        "            _ =>\n"
                                        "                log.n = 0\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);

    const auto handler = generated_function(code, "void look_on(entt::registry& registry");
    CHECK(handler.contains("if (registry.all_of<::cactus_gen::EnemyMode::Chasing>("));
    CHECK(!handler.contains("registry.try_get<::cactus_gen::EnemyMode::Chasing>"));
}

TEST_CASE("Codegen EnTT: large states widen the index and final mask", "[codegen-entt][exclusive-states]") {
    std::string source = "module test\nstate Large:\n";
    for (std::size_t index = 0; index < 257; ++index) {
        source += "    V" + std::to_string(index) + (index == 64 || index == 256 ? " final\n" : "\n");
    }
    ProgramNode program;
    const auto decorated = full_pipeline(source, program);
    const auto code      = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("std::size_t index = 0;"));
    CHECK(code.contains("std::array<std::uint64_t, 5> final_mask{0x0, 0x1, 0x0, 0x0, 0x1}"));
}

TEST_CASE("Codegen: compact domains normalize to the same native strategy", "[codegen][concise]") {
    const std::string declarations = R"(module notation
pub event tick
trait Position:
    var x: float = 0.0
trait Motion:
    var speed: float = 1.0
trait Frozen
)";
    const std::string compact      = R"(rule Move:
    each: Position as p, Motion as m
    without: Frozen
    order by: p.x desc, m.speed
    where: m.speed > 0.0, p.x >= 0.0
    when: true, not false
    on tick:
        p.x += m.speed
)";
    const std::string block        = R"(rule Move:
    each:
        Position as p
        Motion as m
    without:
        Frozen
    order by:
        p.x desc
        m.speed
    where:
        m.speed > 0.0
        p.x >= 0.0
    when:
        true
        not false
    on tick:
        p.x += m.speed
)";
    const auto generate            = [&declarations](const std::string& rules) {
        ErrorReporter errors;
        Lexer lexer(declarations + rules, "notation.cactus", errors);
        auto tokens = lexer.tokenize();
        for (auto& token : tokens) {
            token.location = SourceLocation{"notation.cactus", 1, 1};
        }
        Parser parser(std::move(tokens), errors);
        auto ast = parser.parse_program();
        REQUIRE_FALSE(errors.has_errors());
        SemanticAnalyzer analyzer(errors);
        auto program = analyzer.analyze(ast);
        REQUIRE_FALSE(errors.has_errors());
        return CppEnttCodegen::generate(program);
    };
    CHECK(generate(compact) == generate(block));
}
// ── Total integer arithmetic ───────────────────────────────────────────────

static const std::string& arithmetic_traits() {
    static const std::string value =
        "event tick:\n"
        "    dt: float\n"
        "trait Cell:\n"
        "    var n: int = 0\n"
        "    var d: int = 1\n"
        "    var f: float = 0.0\n"
        "    var v: vec2 = vec2(0.0, 0.0)\n";
    return value;
}

TEST_CASE("Codegen EnTT: int operators in a handler lower to total helpers", "[codegen-entt][numeric-semantics]") {
    const auto code = emit_named_rule(arithmetic_traits() +
                                          "rule R:\n"
                                          "    each:\n"
                                          "        Cell as c\n"
                                          "    on tick:\n"
                                          "        c.n = c.n + c.d - c.n * c.d / c.d % c.d\n"
                                          "        c.d = -c.n\n"
                                          "        c.n = -7\n"
                                          "        c.d = -2147483648 / c.d\n",
                                      "R");
    for (const auto* helper : {"add(", "sub(", "mul(", "div(", "mod(", "neg("}) {
        CAPTURE(helper);
        CHECK(code.contains(std::string("cactus::num::") + helper));
    }
    CHECK(code.contains("= -7;"));
    CHECK(!code.contains("cactus::num::neg(7)"));
    CHECK(code.contains("cactus::num::div((-2147483647 - 1), c.d)"));
}

TEST_CASE("Codegen EnTT: int compound assignments lower to total helpers", "[codegen-entt][numeric-semantics]") {
    const auto code = emit_named_rule(arithmetic_traits() +
                                          "rule R:\n"
                                          "    each:\n"
                                          "        Cell as c\n"
                                          "    on tick:\n"
                                          "        c.n += 2\n"
                                          "        c.n -= c.d\n"
                                          "        c.n *= 3\n"
                                          "        c.n /= c.d\n",
                                      "R");
    CHECK(code.contains("c.n = cactus::num::add(c.n, 2);"));
    CHECK(code.contains("c.n = cactus::num::sub(c.n, c.d);"));
    CHECK(code.contains("c.n = cactus::num::mul(c.n, 3);"));
    CHECK(code.contains("c.n = cactus::num::div(c.n, c.d);"));
    CHECK(!code.contains("+="));
    CHECK(!code.contains("/="));
}

TEST_CASE("Codegen EnTT: int operators in where, order by and reduce lower to total helpers",
          "[codegen-entt][numeric-semantics]") {
    const auto filtered = emit_named_rule(arithmetic_traits() +
                                              "rule R:\n"
                                              "    each:\n"
                                              "        Cell as c\n"
                                              "    where:\n"
                                              "        c.n % 2 == 0\n"
                                              "    on tick:\n"
                                              "        c.f = 1.0\n",
                                          "R");
    CHECK(filtered.contains("cactus::num::mod("));
    const auto ordered = emit_named_rule(arithmetic_traits() +
                                             "rule R:\n"
                                             "    each:\n"
                                             "        Cell as c\n"
                                             "    order by:\n"
                                             "        c.n * 2 desc\n"
                                             "    on tick:\n"
                                             "        c.f = 1.0\n",
                                         "R");
    CHECK(ordered.contains("cactus::num::mul("));
    const auto reduced = emit_named_rule(arithmetic_traits() +
                                             "rule R:\n"
                                             "    each:\n"
                                             "        Cell as c\n"
                                             "    reduce:\n"
                                             "        total = sum(c.n - 1)\n"
                                             "    on tick:\n"
                                             "        let x = total\n",
                                         "R");
    CHECK(reduced.contains("cactus::num::sub("));
}

TEST_CASE("Codegen EnTT: an int constant initializer lowers to total helpers", "[codegen-entt][numeric-semantics]") {
    ProgramNode program;
    auto decorated  = full_pipeline(arithmetic_traits() +
                                       "const:\n"
                                       "    CELL = -7 / 2\n"
                                       "    HALF = 7.0 / 2.0\n",
                                   program);
    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("CELL = cactus::num::div(-7, 2);"));
    CHECK(code.contains("HALF = (7.0F / 2.0F);"));
}

TEST_CASE("Codegen EnTT: float and vector operators stay plain operators", "[codegen-entt][numeric-semantics]") {
    const auto code = emit_named_rule(arithmetic_traits() +
                                          "rule R:\n"
                                          "    each:\n"
                                          "        Cell as c\n"
                                          "    on tick:\n"
                                          "        c.f = c.f / 2.0 + c.f * c.f - -c.f\n"
                                          "        c.f += 1.0\n"
                                          "        c.v = c.v + c.v * 2.0\n"
                                          "        c.v += c.v\n",
                                      "R");
    CHECK(!code.contains("cactus::num::"));
    CHECK(code.contains("c.f += 1.0F;"));
    CHECK(code.contains("c.v += c.v;"));
}

TEST_CASE("Codegen EnTT: the generated file sets the float mode before any other include",
          "[codegen-entt][numeric-semantics]") {
    ProgramNode program;
    auto decorated  = full_pipeline(arithmetic_traits(), program);
    const auto code = CppEnttCodegen::generate(decorated);
    const auto mode = code.find("#include \"common/float_mode.hpp\"\n");
    REQUIRE(mode != std::string::npos);
    CHECK(mode < code.find("#include", mode + 1));
    CHECK(code.find("#include") == mode);
}

TEST_CASE("Codegen EnTT: int operators in call arguments, emit payloads and template arguments use total helpers",
          "[codegen-entt][numeric-semantics]") {
    ProgramNode program;
    auto decorated  = full_pipeline(arithmetic_traits() +
                                       "event Hit:\n"
                                       "    amount: int\n"
                                       "func halve(v: int) int:\n"
                                       "    return v\n"
                                       "template Box(size: int):\n"
                                       "    Cell:\n"
                                       "        n = size / 3\n"
                                       "        d = -size\n"
                                       "entity A from Box(size = 9)\n"
                                       "rule R:\n"
                                       "    each:\n"
                                       "        Cell as c\n"
                                       "    on tick:\n"
                                       "        c.n = halve(c.n * 3)\n"
                                       "        emit Hit:\n"
                                       "            amount = c.d % 4\n",
                                   program);
    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("halve(cactus::num::mul(c.n, 3))"));
    CHECK(code.contains("cactus::num::mod(c.d, 4)"));
    CHECK(code.contains("cactus::num::div(cactus_gen_slot_0, 3)"));
    CHECK(code.contains("cactus::num::neg(cactus_gen_slot_0)"));
}

TEST_CASE("Codegen EnTT: string template arguments pass by const reference, ints by value",
          "[codegen-entt][templates]") {
    ProgramNode program;
    auto decorated  = full_pipeline("trait Label:\n"
                                    "    var text: string = \"\"\n"
                                    "    var size: int = 0\n"
                                    "template Tag(text: string, size: int):\n"
                                    "    Label:\n"
                                    "        text = text\n"
                                    "        size = size\n"
                                    "entity A from Tag(text = \"a\", size = 2)\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("const std::string& cactus_gen_slot_0"));
    CHECK(code.contains("int cactus_gen_slot_1"));
    CHECK_FALSE(code.contains("] std::string cactus_gen_slot_0"));
}

TEST_CASE("Codegen EnTT: a string slot bound from an outer template argument is not copied",
          "[codegen-entt][templates]") {
    ProgramNode program;
    auto decorated  = full_pipeline("trait Label:\n"
                                    "    var text: string = \"\"\n"
                                    "template Inner(text: string):\n"
                                    "    Label:\n"
                                    "        text = text\n"
                                    "template Outer(text: string):\n"
                                    "    use Inner(text = text)\n"
                                    "entity A from Outer(text = \"a\")\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("[[maybe_unused]] const std::string& cactus_gen_slot_1 = cactus_gen_slot_0;"));
    CHECK_FALSE(code.contains("const std::string cactus_gen_slot_"));
}

TEST_CASE("Codegen EnTT: the int side of mixed int and float arithmetic is cast to float",
          "[codegen-entt][numeric-semantics]") {
    ProgramNode program;
    auto decorated  = full_pipeline(arithmetic_traits() +
                                    "entity A:\n"
                                    "    Cell\n"
                                    "rule R:\n"
                                    "    each:\n"
                                    "        Cell as c\n"
                                    "    on tick:\n"
                                    "        c.f = c.n + 0.5\n"
                                    "        c.f = 2.0 * c.n\n"
                                    "        c.f += c.n\n"
                                    "        c.f = c.f * 2.0\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("(static_cast<float>(c.n) + 0.5F)"));
    CHECK(code.contains("(2.0F * static_cast<float>(c.n))"));
    CHECK(code.contains("c.f += static_cast<float>(c.n)"));
    CHECK(code.contains("(c.f * 2.0F)"));
}

// ── Exact float accumulation (dsl-numeric-semantics) ───────────────────────

static std::string accumulation_codegen() {
    ProgramNode program;
    auto decorated = full_pipeline(lifecycle_program_prefix() +
                                       "event Hit\n"
                                       "trait Tally:\n"
                                       "    var total: float = 0.0\n"
                                       "trait Body:\n"
                                       "    var x: float = 0.0\n"
                                       "    var y: float = 0.0\n"
                                       "trait Pair:\n"
                                       "    var a: vec2\n"
                                       "trait Seen:\n"
                                       "    var v: float = 0.0\n"
                                       "entity Game:\n"
                                       "    Tally\n"
                                       "rule Move:\n"
                                       "    each:\n"
                                       "        Body as b\n"
                                       "    on tick:\n"
                                       "        b.x += 0.1\n"
                                       "rule Count:\n"
                                       "    each:\n"
                                       "        Body\n"
                                       "    on tick:\n"
                                       "        Game[Tally].total += 1.0\n"
                                       "rule PushA:\n"
                                       "    each:\n"
                                       "        Pair as p\n"
                                       "    on tick:\n"
                                       "        p.a.x += 1.0\n"
                                       "rule PushB:\n"
                                       "    each:\n"
                                       "        Pair as p\n"
                                       "    on tick:\n"
                                       "        p.a -= vec2(2.0, 1.0)\n"
                                       "rule PushC:\n"
                                       "    each:\n"
                                       "        Pair as p\n"
                                       "    on tick:\n"
                                       "        p.a.y += 3.0\n"
                                       "rule Bump:\n"
                                       "    each:\n"
                                       "        Body as b\n"
                                       "    on Hit:\n"
                                       "        b.y += 1.0\n"
                                       "rule Watch:\n"
                                       "    each:\n"
                                       "        Pair as p\n"
                                       "        Seen as s\n"
                                       "    on tick:\n"
                                       "        s.v = p.a.x + Game[Tally].total\n",
                                   program);
    return CppEnttCodegen::generate(decorated);
}

TEST_CASE("Codegen EnTT: a lone per-row accumulation stays a plain +=", "[codegen-entt][write-kinds]") {
    const auto code = accumulation_codegen();
    const auto move = generated_function(code, "void move_on(entt::registry& registry");
    CHECK(move.contains("b.x += 0.1F;"));
    CHECK(!code.contains("generated_accumulation__Body__x"));
}

TEST_CASE("Codegen EnTT: pair recipients do not shadow target bindings", "[codegen-entt][dungeon-regression]") {
    for (const bool target_first : {false, true}) {
        ProgramNode program;
        const std::string bindings = target_first ? "        target: Body\n        other: Body\n"
                                                  : "        other: Body\n        target: Body\n";
        const auto decorated =
            full_pipeline(lifecycle_program_prefix() + "trait Body\nevent Touch\nrule Visit:\n    pairs:\n" + bindings +
                              "    where: target != other\n    on tick:\n        emit Touch to target\n"
                              "rule Receive:\n    each: Body\n    on Touch:\n        return\n",
                          program);
        const auto code      = CppEnttCodegen::generate(decorated);
        const auto visit     = generated_function(code, "void visit_on(entt::registry& registry");
        const auto recipient = extract_temp_name(visit, "cactus_gen_recipient_");
        REQUIRE_FALSE(recipient.empty());
        CHECK(visit.contains("auto target = " + recipient + ";"));
        CHECK_FALSE(visit.contains("auto target = target;"));
    }
}

TEST_CASE("Codegen EnTT: pair predicates settle buffered fields through mutable cells",
          "[codegen-entt][dungeon-regression][write-kinds]") {
    ProgramNode program;
    const auto decorated =
        full_pipeline(lifecycle_program_prefix() +
                          "trait Body:\n    var health: float = 10.0\n    let code: int = 0\n"
                          "event Hit\nrule Hurt:\n    each: Body as body\n    on Hit:\n        body.health -= 1.0\n"
                          "rule Observe:\n    pairs:\n        a: Body\n        b: Body\n"
                          "    where:\n        a != b\n        b[Body].health > 0.0\n        b[Body].code >= 0\n"
                          "    limit: 1 per a\n    on tick:\n        emit Hit to b\n",
                      program);
    const auto code    = CppEnttCodegen::generate(decorated);
    const auto observe = generated_function(code, "void observe_on(entt::registry& registry");
    CHECK(observe.contains("health().settle(registry.get<::cactus_gen::Body>(b).health)"));
    CHECK_FALSE(observe.contains("health().settle(registry.get<const ::cactus_gen::Body>(b).health)"));
    CHECK(observe.contains("registry.get<const ::cactus_gen::Body>(b).code"));
}

TEST_CASE("Codegen EnTT: accumulations that can meet are buffered", "[codegen-entt][write-kinds]") {
    const auto code = accumulation_codegen();
    // Many rows add to one named entity.
    const auto count = generated_function(code, "void count_on(entt::registry& registry");
    CHECK(
        count.contains("::cactus_gen::detail::accumulation<::cactus_gen::Tally>::total().add(::cactus_gen::detail::"
                       "generated_named_slots().test.Game, "
                       "named_game_tally.total, 1.0F);"));
    // Several handlers add to one field, some through a component.
    const auto push_a = generated_function(code, "void push_a_on(entt::registry& registry");
    CHECK(push_a.contains("::cactus_gen::detail::accumulation<::cactus_gen::Pair>::a().add(entity, p.a.x, 1.0F);"));
    const auto push_b = generated_function(code, "void push_b_on(entt::registry& registry");
    CHECK(push_b.contains("::cactus_gen::detail::accumulation<::cactus_gen::Pair>::a().subtract(entity, p.a, "));
    const auto push_c = generated_function(code, "void push_c_on(entt::registry& registry");
    CHECK(push_c.contains("::cactus_gen::detail::accumulation<::cactus_gen::Pair>::a().add(entity, p.a.y, 3.0F, 1);"));
    // Several occurrences of one event add to one field.
    const auto bump = generated_function(code, "void bump_on(entt::registry& registry");
    CHECK(bump.contains("::cactus_gen::detail::accumulation<::cactus_gen::Body>::y().add(entity, b.y, 1.0F);"));
}

TEST_CASE("Codegen EnTT: a reader of a buffered field settles only the cells it reads", "[codegen-entt][write-kinds]") {
    const auto code  = accumulation_codegen();
    const auto watch = generated_function(code, "void watch_on(entt::registry& registry");
    CHECK(watch.contains("::cactus_gen::detail::accumulation<::cactus_gen::Pair>::a().settle(p.a).x"));
    CHECK(watch.contains(
        "::cactus_gen::detail::accumulation<::cactus_gen::Tally>::total().settle(named_game_tally.total)"));
    const auto dispatch = without_linearization_harness(generated_function(
        code, "void generated_dispatch_phase(entt::registry& registry, const ::cactus_gen::test::TickPhase& phase)"));
    CHECK(!dispatch.contains(".flush();"));
}

TEST_CASE("Codegen EnTT: an accumulation through a pair binding keys its cell by that entity", "[codegen-entt][write-kinds]") {
    ProgramNode program;
    auto decorated   = full_pipeline(lifecycle_program_prefix() +
                                         "trait Actor:\n"
                                         "    var height: float = 0.0\n"
                                         "    var lift: float = 0.0\n"
                                         "trait Surface:\n"
                                         "    var top: float = 0.0\n"
                                         "rule Lift:\n"
                                         "    pairs:\n"
                                         "        actor: Actor\n"
                                         "        surface: Surface\n"
                                         "    where:\n"
                                         "        surface[Surface].top <= actor[Actor].height\n"
                                         "    limit: 1 per actor\n"
                                         "    on tick:\n"
                                         "        actor[Actor].lift += 1.0\n"
                                         "rule Sink:\n"
                                         "    each:\n"
                                         "        Actor as a\n"
                                         "    on tick:\n"
                                         "        a.lift -= 2.0\n",
                                     program);
    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(
        code.contains("::cactus_gen::detail::accumulation<::cactus_gen::Actor>::lift().add(actor, "
                      "registry.get<::cactus_gen::Actor>(actor).lift, 1.0F);"));
}

TEST_CASE("Codegen EnTT: a non-accumulating write of a buffered field settles its cell first", "[codegen-entt][write-kinds]") {
    ProgramNode program;
    auto decorated   = full_pipeline(lifecycle_program_prefix() +
                                         "trait Pool:\n"
                                         "    var level: float = 0.0\n"
                                         "rule Fill:\n"
                                         "    each:\n"
                                         "        Pool as p\n"
                                         "    on tick:\n"
                                         "        p.level += 1.0\n"
                                         "rule Drain:\n"
                                         "    each:\n"
                                         "        Pool as p\n"
                                         "    on tick:\n"
                                         "        p.level += 2.0\n"
                                         "rule Reset:\n"
                                         "    each:\n"
                                         "        Pool as p\n"
                                         "    after:\n"
                                         "        Fill\n"
                                         "        Drain\n"
                                         "    on tick:\n"
                                         "        p.level *= 0.5\n",
                                     program);
    const auto code  = CppEnttCodegen::generate(decorated);
    const auto reset = generated_function(code, "void reset_on(entt::registry& registry");
    CHECK(reset.contains("::cactus_gen::detail::accumulation<::cactus_gen::Pool>::level().settle(p.level) *= 0.5F;"));
}

TEST_CASE("Codegen EnTT: an access with no settle site flushes on entry", "[codegen-entt][write-kinds]") {
    ProgramNode program;
    auto decorated   = full_pipeline(lifecycle_program_prefix() +
                                         "trait Pool:\n"
                                         "    var level: float = 0.0\n"
                                         "trait Seen:\n"
                                         "    var level: float = 0.0\n"
                                         "entity Tank:\n"
                                         "    Pool\n"
                                         "    Seen\n"
                                         "rule Fill:\n"
                                         "    each:\n"
                                         "        Pool as p\n"
                                         "    on tick:\n"
                                         "        p.level += 1.0\n"
                                         "rule Drain:\n"
                                         "    each:\n"
                                         "        Pool as p\n"
                                         "    on tick:\n"
                                         "        p.level -= 2.0\n"
                                         "rule Peek:\n"
                                         "    each:\n"
                                         "        Seen as s\n"
                                         "    on tick:\n"
                                         "        match Tank:\n"
                                         "            Pool as pool =>\n"
                                         "                s.level = pool.level\n",
                                     program);
    const auto code     = CppEnttCodegen::generate(decorated);
    const auto dispatch = without_linearization_harness(generated_function(
        code, "void generated_dispatch_phase(entt::registry& registry, const ::cactus_gen::test::TickPhase& phase)"));
    const auto flush    = dispatch.find("::cactus_gen::detail::accumulation<::cactus_gen::Pool>::level().flush();");
    REQUIRE(flush != std::string::npos);
    CHECK(flush < dispatch.find("::cactus_gen::detail::peek_on(registry, phase);"));
    CHECK(count_occurrences(dispatch, ".flush();") == 1);
}

TEST_CASE("Codegen EnTT: the commit flushes every buffered field first", "[codegen-entt][write-kinds]") {
    const auto code   = accumulation_codegen();
    const auto commit = generated_function(code, "void generated_commit_activation");
    const auto flush  = commit.find("generated_flush_accumulations();");
    REQUIRE(flush != std::string::npos);
    CHECK(flush < commit.find("commit_activation(activation"));
    const auto flush_all = generated_function(code, "void generated_flush_accumulations()");
    for (const auto* table : {"accumulation<::cactus_gen::Tally>::total",
                              "accumulation<::cactus_gen::Pair>::a",
                              "accumulation<::cactus_gen::Body>::y"}) {
        CHECK(flush_all.contains(std::string("::cactus_gen::detail::") + table + "().flush();"));
    }
    const auto drain = generated_function(code, "void generated_drain_event_cascade(entt::registry& registry)");
    CHECK(drain.contains("generated_flush_accumulations();"));
}

TEST_CASE("Codegen EnTT: a program without buffered accumulation emits no tables", "[codegen-entt][write-kinds]") {
    ProgramNode program;
    auto decorated   = full_pipeline(lifecycle_program_prefix() +
                                         "rule Age:\n"
                                         "    each:\n"
                                         "        Dying as d\n"
                                         "    on tick:\n"
                                         "        d.elapsed += tick.dt\n",
                                     program);
    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(!code.contains("generated_accumulation"));
    CHECK(!code.contains("generated_flush_accumulations"));
}
TEST_CASE("Codegen EnTT: an extern handler that reads a buffered field flushes it on entry", "[codegen-entt][write-kinds]") {
    ProgramNode program;
    auto decorated   = full_pipeline(lifecycle_program_prefix() +
                                         "trait Pool:\n"
                                         "    var level: float = 0.0\n"
                                         "rule Fill:\n"
                                         "    each:\n"
                                         "        Pool as p\n"
                                         "    on tick:\n"
                                         "        p.level += 1.0\n"
                                         "rule Drain:\n"
                                         "    each:\n"
                                         "        Pool as p\n"
                                         "    on tick:\n"
                                         "        p.level -= 2.0\n"
                                         "extern rule Gauge:\n"
                                         "    each:\n"
                                         "        Pool\n"
                                         "    on tick:\n"
                                         "        reads:\n"
                                         "            Pool\n",
                                     program);
    const auto code     = CppEnttCodegen::generate(decorated);
    const auto dispatch = without_linearization_harness(generated_function(
        code, "void generated_dispatch_phase(entt::registry& registry, const ::cactus_gen::test::TickPhase& phase)"));
    CHECK(count_occurrences(dispatch, "::cactus_gen::detail::accumulation<::cactus_gen::Pool>::level().flush();") == 1);
}

TEST_CASE("Codegen EnTT: a native read of a buffered field flushes it on entry",
          "[codegen-entt][write-kinds][native-field-reads]") {
    ProgramNode program;
    auto decorated   = full_pipeline("module std.transform.flat\n" + lifecycle_program_prefix() +
                                         "pub trait WorldTransform:\n"
                                         "    var position: vec2 = vec2(0.0, 0.0)\n"
                                         "trait Seen:\n"
                                         "    var x: float = 0.0\n"
                                         "pub extern func world_position(of: entity_id) vec2\n"
                                         "entity Mover:\n"
                                         "    WorldTransform\n"
                                         "rule PushA:\n"
                                         "    each:\n"
                                         "        WorldTransform as t\n"
                                         "    on tick:\n"
                                         "        t.position.x += 1.0\n"
                                         "rule PushB:\n"
                                         "    each:\n"
                                         "        WorldTransform as t\n"
                                         "    on tick:\n"
                                         "        t.position.x += 2.0\n"
                                         "rule Look:\n"
                                         "    each:\n"
                                         "        Seen as s\n"
                                         "    on tick:\n"
                                         "        s.x = world_position(Mover).x\n",
                                     program);
    const auto code     = CppEnttCodegen::generate(decorated);
    const auto dispatch = without_linearization_harness(
        generated_function(code,
                           "void generated_dispatch_phase(entt::registry& registry, const "
                           "::cactus_gen::stdlib::transform::flat::TickPhase& phase)"));
    const auto flush =
        dispatch.find("::cactus_gen::detail::accumulation<::cactus_gen::WorldTransform>::position().flush();");
    REQUIRE(flush != std::string::npos);
    CHECK(flush < dispatch.find("::cactus_gen::detail::look_tick(registry, phase);"));
}

TEST_CASE("Codegen EnTT: a handler that may move component storage rebases after", "[codegen-entt][write-kinds]") {
    ProgramNode program;
    auto decorated   = full_pipeline(lifecycle_program_prefix() +
                                         "trait Pair:\n"
                                         "    var a: float = 0.0\n"
                                         "extern func poke()\n"
                                         "rule PushA:\n"
                                         "    each:\n"
                                         "        Pair as p\n"
                                         "    on tick:\n"
                                         "        p.a += 1.0\n"
                                         "rule PushB:\n"
                                         "    each:\n"
                                         "        Pair as p\n"
                                         "    on tick:\n"
                                         "        p.a += 2.0\n"
                                         "rule Poke:\n"
                                         "    on tick:\n"
                                         "        poke()\n",
                                     program);
    const auto code     = CppEnttCodegen::generate(decorated);
    const auto dispatch = without_linearization_harness(generated_function(
        code, "void generated_dispatch_phase(entt::registry& registry, const ::cactus_gen::test::TickPhase& phase)"));
    CHECK(!dispatch.contains(".flush();"));
    const auto poke = dispatch.find("::cactus_gen::detail::poke_on(registry, phase);");
    REQUIRE(poke != std::string::npos);
    CHECK(dispatch.find("::generated_rebase_accumulations(registry);", poke) != std::string::npos);
    CHECK(count_occurrences(dispatch, "::generated_rebase_accumulations(registry);") == 1);
    const auto rebase = generated_function(code, "inline void generated_rebase_accumulations(entt::registry& registry)");
    CHECK(rebase.contains("::cactus_gen::detail::accumulation<::cactus_gen::Pair>::a().rebase("));
    CHECK(rebase.contains("registry.try_get<::cactus_gen::Pair>(entity)"));
    CHECK(rebase.contains("cactus::runtime::accumulation_cell(trait->a, component)"));
}
// ── Hierarchy facts select the strategy (hierarchy-forest) ─────────────────

namespace {

const std::string kHierarchyPrelude =
    "extern event frame:\n"
    "    dt: float\n"
    "phase tick:\n"
    "    from:\n"
    "        frame\n"
    "trait Parent:\n"
    "    let parent: entity_id\n"
    "trait Hand\n"
    "trait Item\n"
    "pub extern event Grab:\n"
    "    item: entity_id\n"
    "entity Root:\n"
    "    Hand\n";

// Runs the link-time passes a build runs, so the hierarchy facts are derived.
std::string hierarchy_program(const std::string& body, ProgramNode& program) {
    ErrorReporter errors;
    Lexer lexer("module game\n" + kHierarchyPrelude + body, "game.cactus", errors);
    Parser parser(lexer.tokenize(), errors);
    program = parser.parse_program();
    REQUIRE_FALSE(errors.has_errors());
    SemanticAnalyzer analyzer(errors);
    auto decorated = analyzer.analyze(program);
    REQUIRE_FALSE(errors.has_errors());
    derive_archetype_reachability(decorated, errors);
    INFO((errors.diagnostics().empty() ? std::string{} : errors.diagnostics().front().message));
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(decorated.hierarchy.derived);
    return CppEnttCodegen::generate(decorated);
}

const std::string kCycleCheck = "cactus::runtime::entt_backend::reparent_would_cycle(";

}  // namespace

TEST_CASE("Codegen EnTT: a program without a reparent emits no cycle check", "[codegen-entt][hierarchy]") {
    ProgramNode program;
    const auto code = hierarchy_program("template Arm:\n"
                                        "    Hand\n"
                                        "    children:\n"
                                        "        entity Finger:\n"
                                        "            Item\n"
                                        "            children:\n"
                                        "                entity Nail:\n"
                                        "                    Item\n"
                                        "rule Wave:\n"
                                        "    each:\n"
                                        "        Hand\n"
                                        "    on tick:\n"
                                        "        spawn Arm()\n"
                                        "rule Drop:\n"
                                        "    each:\n"
                                        "        Item\n"
                                        "    on tick:\n"
                                        "        remove Parent\n",
                                        program);
    CHECK_FALSE(code.contains(kCycleCheck));
    CHECK(code.contains("constexpr auto kCactusHierarchyStrategy = "
                        "cactus::runtime::entt_backend::HierarchyStrategy::CreationSweep;"));
    CHECK(code.contains("constexpr std::uint32_t kCactusHierarchyDepthBound = 2;"));
}

TEST_CASE("Codegen EnTT: an add Parent is checked at commit and selects depth order", "[codegen-entt][hierarchy]") {
    ProgramNode program;
    const auto code = hierarchy_program("rule PickUp:\n"
                                        "    each:\n"
                                        "        Hand\n"
                                        "    on Grab:\n"
                                        "        add Parent to Grab.item:\n"
                                        "            parent = self\n",
                                        program);
    CHECK(count_occurrences(code, kCycleCheck) == 1);
    const auto check  = code.find(kCycleCheck);
    const auto commit = code.find("registry.emplace_or_replace<::cactus_gen::game::Parent>(", check);
    REQUIRE(commit != std::string::npos);
    CHECK(check < commit);
    CHECK(code.contains("constexpr auto kCactusHierarchyStrategy = "
                        "cactus::runtime::entt_backend::HierarchyStrategy::DepthOrder;"));
    CHECK_FALSE(code.contains("kCactusHierarchyDepthBound"));
}

TEST_CASE("Codegen EnTT: an extern add Parent capability is checked at commit", "[codegen-entt][hierarchy]") {
    ProgramNode program;
    const auto code = hierarchy_program("extern rule HostRig:\n"
                                        "    on tick:\n"
                                        "        commands:\n"
                                        "            add Parent\n",
                                        program);
    CHECK(code.contains(
        "if (cactus::runtime::entt_backend::reparent_would_cycle("
        "cactus::runtime::entt_backend::hierarchy_index<::cactus_gen::game::Parent>(registry), target, value.parent)) "
        "{ return; }"));
}

TEST_CASE("Codegen EnTT: declared entities load parent first and connect the index", "[codegen-entt][hierarchy]") {
    ProgramNode program;
    const auto code = hierarchy_program("entity Sword:\n"
                                        "    Item\n"
                                        "    Parent:\n"
                                        "        parent = Palm\n"
                                        "entity Palm:\n"
                                        "    Hand\n",
                                        program);
    const auto init = generated_function(code, "void generated_init_project(entt::registry& registry)");
    const auto connect =
        init.find("cactus::runtime::entt_backend::hierarchy_index<::cactus_gen::game::Parent>(registry);");
    const auto palm    = init.find("palm_at(registry");
    const auto sword   = init.find("sword_at(registry");
    REQUIRE(connect != std::string::npos);
    REQUIRE(palm != std::string::npos);
    REQUIRE(sword != std::string::npos);
    CHECK(connect < palm);
    CHECK(palm < sword);
}

TEST_CASE("Codegen EnTT: output has no lint suppression region, reserved names, or dynamic constant init",
          "[codegen-entt][lint]") {
    ProgramNode program;
    auto decorated  = full_pipeline("event tick:\n"
                                    "    dt: float\n"
                                    "const:\n"
                                    "    GREETING = \"hello\"\n"
                                    "    ORIGIN = vec3(1.0, 2.0, 3.0)\n"
                                    "trait Label:\n"
                                    "    var text: string = \"\"\n"
                                    "    var size: int = 0\n"
                                    "    var enabled: bool = true\n"
                                    "template Tag(text: string, size: int):\n"
                                    "    Label:\n"
                                    "        text = text\n"
                                    "        size = size\n"
                                    "entity A from Tag(text = GREETING, size = 2)\n"
                                    "rule Grow:\n"
                                    "    each:\n"
                                    "        Label as l\n"
                                    "    where:\n"
                                    "        l.enabled\n"
                                    "    on tick:\n"
                                    "        l.size += 1\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);
    CHECK_FALSE(code.contains("NOLINTBEGIN"));
    CHECK_FALSE(code.contains("NOLINTEND"));
    CHECK_FALSE(code.contains("inline const "));
    CHECK_FALSE(code.contains("entt::registry&,"));
    CHECK_FALSE(code.contains("std::string text{}"));
    const std::regex reserved(R"(\b[A-Za-z0-9_]*__[A-Za-z0-9_]*\b)");
    std::smatch match;
    const bool has_reserved = std::regex_search(code, match, reserved);
    INFO("reserved identifier: " << (has_reserved ? match.str() : std::string{}));
    CHECK_FALSE(has_reserved);
}

TEST_CASE("Codegen EnTT: float literals equal to a std::numbers constant are spelled by name",
          "[codegen-entt][lint]") {
    ProgramNode program;
    auto decorated  = full_pipeline("event tick:\n"
                                    "    dt: float\n"
                                    "const:\n"
                                    "    HALF_TURN = 3.14159265\n"
                                    "trait Wave:\n"
                                    "    var angle: float = 0.0\n"
                                    "entity A:\n"
                                    "    Wave\n"
                                    "rule Advance:\n"
                                    "    each:\n"
                                    "        Wave as w\n"
                                    "    on tick:\n"
                                    "        w.angle = w.angle * 1.41421356 + 0.435\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("inline constexpr float HALF_TURN = std::numbers::pi_v<float>;"));
    CHECK(code.contains("std::numbers::sqrt2_v<float>"));
    CHECK(code.contains("0.435F"));
    CHECK_FALSE(code.contains("3.14159265F"));
    CHECK_FALSE(code.contains("1.41421356F"));
}

static const std::string RANGED_DECLARATIONS =
    "event tick:\n"
    "    dt: float\n"
    "trait Volume:\n"
    "    let max_x: int = 3\n"
    "trait Cell:\n"
    "    let volume: entity_id\n"
    "    let x: int in range(0, volume[Volume].max_x + 1)\n"
    "trait Glow:\n"
    "    let level: int in range(0, 4)\n"
    "template CellT:\n"
    "    Cell\n"
    "entity Grid:\n"
    "    Volume\n"
    "entity Corner from CellT:\n"
    "    Cell:\n"
    "        volume = Grid\n"
    "        x = 3\n";

TEST_CASE("Codegen EnTT: traits without ranges emit no range checks", "[codegen-entt][ranged-fields]") {
    ProgramNode program;
    auto decorated  = full_pipeline("event tick:\n"
                                    "    dt: float\n"
                                    "trait Cell:\n"
                                    "    let x: int\n"
                                    "template CellT:\n"
                                    "    Cell\n"
                                    "entity C:\n"
                                    "    Cell\n"
                                    "rule Make:\n"
                                    "    on tick:\n"
                                    "        spawn CellT:\n"
                                    "            Cell:\n"
                                    "                x = 3\n"
                                    "        add Cell to C:\n"
                                    "            x = 4\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);
    CHECK_FALSE(code.contains("Range Checks"));
    CHECK_FALSE(code.contains("check_ranges_"));
    CHECK_FALSE(code.contains("passes_range_check"));
    CHECK_FALSE(code.contains("range_value_"));
}

TEST_CASE("Codegen EnTT: a ranged trait gets one check reading its container", "[codegen-entt][ranged-fields]") {
    ProgramNode program;
    auto decorated  = full_pipeline(RANGED_DECLARATIONS, program);
    const auto code = CppEnttCodegen::generate(decorated);
    const auto check = generated_function(code, "check_ranges_cell(");
    CHECK(check.contains("if (!registry.valid(value.volume))"));
    CHECK(check.contains("Volume>(value.volume)"));
    CHECK(check.contains("const int hi = cactus::num::add(cactus_gen_container_0->max_x, 1);"));
    CHECK(check.contains("if (value.x < lo || value.x >= hi)"));
    CHECK_FALSE(code.contains("check_ranges_volume("));
}

TEST_CASE("Codegen EnTT: a declared entity with a ranged trait loads only after its check",
          "[codegen-entt][ranged-fields]") {
    ProgramNode program;
    auto decorated  = full_pipeline(RANGED_DECLARATIONS, program);
    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("if (::cactus_gen::detail::test::corner_nodes::passes_range_checks(registry)) {"));
    CHECK(code.contains("cactus::runtime::entt_backend::release_entity(registry, "));
    CHECK(code.contains("::cactus_gen::detail::test::create_grid_at(registry, "));
    CHECK_FALSE(code.contains("grid_nodes::passes_range_checks"));
}

TEST_CASE("Codegen EnTT: immediate spawn, add and project of a ranged trait check before writing",
          "[codegen-entt][ranged-fields]") {
    ProgramNode program;
    auto decorated  = full_pipeline(RANGED_DECLARATIONS +
                                       "rule Make:\n"
                                       "    on tick:\n"
                                       "        spawn CellT:\n"
                                       "            Cell:\n"
                                       "                volume = Grid\n"
                                       "                x = 9\n"
                                       "        add Glow to Grid:\n"
                                       "            level = 7\n"
                                       "        project Glow to Grid:\n"
                                       "            level = 5\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);
    const auto make = generated_function(code, "make_on(");
    CHECK(make.contains("::cactus_gen::detail::cell_t_nodes::range_value_node_cell()"));
    CHECK(make.contains("cactus_gen_range_value_0.x = 9;"));
    CHECK(make.contains("passes_range_check(::cactus_gen::detail::check_ranges_glow(registry, "));
    CHECK(make.contains("Glow>(registry, ::cactus_gen::detail::generated_named_slots().test.Grid) = "));
}

TEST_CASE("Codegen EnTT: guards name a compound predicate instead of negating it in place", "[codegen-entt][lint]") {
    ProgramNode program;
    auto decorated  = full_pipeline("event tick:\n"
                                    "    dt: float\n"
                                    "trait Gate:\n"
                                    "    var open: bool = true\n"
                                    "    var paused: bool = false\n"
                                    "    var size: int = 0\n"
                                    "    var hits: int = 0\n"
                                    "entity A:\n"
                                    "    Gate\n"
                                    "rule Single:\n"
                                    "    each:\n"
                                    "        Gate as g\n"
                                    "    where:\n"
                                    "        not g.paused\n"
                                    "    on tick:\n"
                                    "        g.size += 1\n"
                                    "rule Both:\n"
                                    "    each:\n"
                                    "        Gate as g\n"
                                    "    where:\n"
                                    "        g.open\n"
                                    "        g.size > 2\n"
                                    "    on tick:\n"
                                    "        g.hits += 1\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("if (const bool cactus_admitted = !g.paused; !cactus_admitted) { return; }"));
    CHECK(code.contains("if (const bool cactus_admitted = g.open && (g.size > 2); !cactus_admitted) { return; }"));
    CHECK_FALSE(code.contains("!(("));
}

TEST_CASE("Codegen EnTT: string constants are views read into std::string where a string value is needed",
          "[codegen-entt][lint][const]") {
    ProgramNode program;
    auto decorated  = full_pipeline("use std.text as text\n"
                                    "event tick:\n"
                                    "    dt: float\n"
                                    "const:\n"
                                    "    GREETING = \"hello\"\n"
                                    "    ALIAS = GREETING\n"
                                    "    LOUD = shout(GREETING)\n"
                                    "func shout(s: string) string:\n"
                                    "    return s\n"
                                    "func greeting() string:\n"
                                    "    return GREETING\n"
                                    "trait Label:\n"
                                    "    var text: string = \"\"\n"
                                    "entity A:\n"
                                    "    Label\n"
                                    "rule Write:\n"
                                    "    each:\n"
                                    "        Label as l\n"
                                    "    on tick:\n"
                                    "        l.text = ALIAS\n"
                                    "        l.text = shout(GREETING)\n"
                                    "        l.text = text.format(\"{}!\", GREETING)\n",
                                    program);
    const auto code = CppEnttCodegen::generate(decorated);
    CHECK(code.contains("inline constexpr std::string_view GREETING = \"hello\";"));
    CHECK(code.contains("inline constexpr std::string_view ALIAS = ::cactus_gen::test::GREETING;"));
    CHECK(code.contains("inline const std::string& LOUD()"));
    CHECK(code.contains(
        "static const std::string value = ::cactus_gen::test::shout(std::string{::cactus_gen::test::GREETING});"));
    CHECK(code.contains("return std::string{::cactus_gen::test::GREETING};"));
    CHECK(code.contains("= std::string{::cactus_gen::test::ALIAS};"));
    CHECK(code.contains("::cactus_gen::test::shout(std::string{::cactus_gen::test::GREETING})"));
    CHECK(code.contains("std::format(\"{}!\", std::string{::cactus_gen::test::GREETING})"));
}
// ── Relations (dsl-relations) ───────────────────────────────────────────────

static const std::string& relation_traits() {
    static const std::string value =
        "event tick:\n"
        "    dt: float\n"
        "event Done\n"
        "trait Walker:\n"
        "    var tile: entity_id\n"
        "trait Tile:\n"
        "    var code: int = 0\n"
        "relation Route:\n"
        "    from: Tile\n"
        "    to: Tile\n"
        "    let cost: int = 1\n";
    return value;
}

TEST_CASE("Codegen EnTT: an end-key join looks rows up by end instead of a product",
          "[codegen-entt][relations]") {
    const auto code = emit_named_rule(relation_traits() +
                                          "rule Follow:\n"
                                          "    pairs:\n"
                                          "        w: Walker\n"
                                          "        r: Route\n"
                                          "    where:\n"
                                          "        r.from == w[Walker].tile\n"
                                          "    on tick:\n"
                                          "        emit Done to r.to\n",
                                      "Follow");
    CHECK(code.contains("cactus_rows.for_each_from(registry.get<const ::cactus_gen::Walker>(w).tile"));
    CHECK_FALSE(code.contains("for (const auto& cactus_row : cactus_rows.rows())"));
    CHECK(code.contains("registry.valid(r.to)"));
}

static std::string tested_pair_rule(const std::string& test) {
    return relation_traits() +
           "relation Next:\n"
           "    from: Tile\n"
           "    to: Tile\n"
           "rule Linked:\n"
           "    pairs:\n"
           "        a: Tile\n"
           "        b: Tile\n"
           "    where:\n"
           "        " + test + "\n"
           "    on tick:\n"
           "        emit Done to b\n";
}

TEST_CASE("Codegen EnTT: a relation test over both entity bindings walks the left end's rows",
          "[codegen-entt][relations]") {
    const auto code = emit_named_rule(tested_pair_rule("Next(a, b)"), "Linked");
    CHECK(code.contains("cactus::runtime::entt_backend::relation_partners<true>(registry, "));
    CHECK(code.contains("Next>(registry), a, "));
    CHECK_FALSE(code.contains("        for (auto a : a_snapshot) {\n            for (auto b : b_snapshot) {"));

    const auto reversed = emit_named_rule(tested_pair_rule("Next(b, a)"), "Linked");
    CHECK(reversed.contains("cactus::runtime::entt_backend::relation_partners<false>(registry, "));
}

TEST_CASE("Codegen EnTT: a relation test that does not fix both bindings stays a product",
          "[codegen-entt][relations]") {
    for (const std::string test : {"not Next(a, b)", "Next(a, _)", "Next(a, a)", "Next(a, b) or a[Tile].code > 0"}) {
        INFO(test);
        const auto code = emit_named_rule(tested_pair_rule(test), "Linked");
        CHECK_FALSE(code.contains("relation_partners"));
        CHECK(code.contains("        for (auto a : a_snapshot) {\n            for (auto b : b_snapshot) {"));
    }
    const auto unindexed = emit_named_rule(tested_pair_rule("Next(a, b)"), "Linked", false);
    CHECK_FALSE(unindexed.contains("relation_partners"));
}

TEST_CASE("Codegen EnTT: a union of identity and relation branches merges their partners once",
          "[codegen-entt][relations][union]") {
    for (const std::string test : {"Next(a, b) or a == b", "b == a or (Next(b, a) and a[Tile].code > 0)"}) {
        INFO(test);
        const auto code = emit_named_rule(tested_pair_rule(test), "Linked");
        CHECK(code.contains("cactus::runtime::entt_backend::relation_partners<"));
        CHECK(code.contains("registry.valid(cactus_member) && "));
        CHECK(code.contains("cactus::runtime::entt_backend::sort_unique_in_creation_order(registry, "));
        CHECK_FALSE(code.contains("        for (auto a : a_snapshot) {\n            for (auto b : b_snapshot) {"));
    }
    const auto unindexed = emit_named_rule(tested_pair_rule("Next(a, b) or a == b"), "Linked", false);
    CHECK_FALSE(unindexed.contains("sort_unique_in_creation_order"));
}

static std::string grid_rule(const std::string& predicate) {
    return "event tick:\n"
           "    dt: float\n"
           "event Hit\n"
           "trait Board:\n"
           "    let size: int = 8\n"
           "trait Spot:\n"
           "    let board: entity_id\n"
           "    let x: int in range(0, board[Board].size)\n"
           "    let z: int in range(0, board[Board].size)\n"
           "trait Probe:\n"
           "    var lo: int = 0\n"
           "    var hi: int = 3\n"
           "    var x: float = 0.0\n"
           "    var z: float = 0.0\n"
           "rule Sense:\n"
           "    pairs:\n"
           "        probe: Probe as p\n"
           "        spot: Spot as s\n"
           "    where:\n"
           "        " + predicate + "\n"
           "    on tick:\n"
           "        emit Hit to spot\n";
}

TEST_CASE("Codegen EnTT: bounds on ranged cell fields visit a grid region", "[codegen-entt][grid-region]") {
    const auto box = emit_named_rule(grid_rule("s.x >= p.lo and s.x <= p.hi and p.lo <= s.z"), "Sense");
    CHECK(box.contains("cactus::runtime::entt_backend::DenseKeyIndex<2>"));
    CHECK(box.contains(".find_region(registry, cactus_lo, cactus_hi, cactus_region);"));
    CHECK(box.contains("cactus_lo[0] = static_cast<std::int64_t>(std::floor("));
    CHECK(box.contains("cactus_hi[1] = std::numeric_limits<std::int64_t>::max();"));
    CHECK(box.contains(".block = cactus_cell.board"));
    CHECK_FALSE(box.contains("        for (auto probe : probe_snapshot) {\n            for (auto spot : spot_snapshot) {"));

    const auto disk = emit_named_rule(
        grid_rule("(p.x - s.x) * (p.x - s.x) + (s.z - p.z) * (s.z - p.z) < 9.0"), "Sense");
    CHECK(disk.contains("const double cactus_reach = std::sqrt(std::max(0.0, "));
    CHECK(disk.contains(" - cactus_reach))"));
    CHECK(disk.contains(" + cactus_reach))"));
    CHECK(disk.contains(".find_region("));

    const auto unindexed = emit_named_rule(grid_rule("s.x >= p.lo"), "Sense", false);
    CHECK_FALSE(unindexed.contains("find_region"));
}

TEST_CASE("Codegen EnTT: a row binding without an end-key join is a product", "[codegen-entt][relations]") {
    const auto code = emit_named_rule(relation_traits() +
                                          "rule Costly:\n"
                                          "    pairs:\n"
                                          "        w: Walker\n"
                                          "        r: Route\n"
                                          "    where:\n"
                                          "        r.cost > 2\n"
                                          "    on tick:\n"
                                          "        emit Done to w\n",
                                      "Costly");
    CHECK(code.contains("for (const auto& cactus_row : cactus_rows.rows())"));
    CHECK(code.contains("r.row.cost > 2"));
    CHECK_FALSE(code.contains("for_each_from"));
}

TEST_CASE("Codegen EnTT: a unary row domain walks the store's rows", "[codegen-entt][relations]") {
    const auto code = emit_named_rule(relation_traits() +
                                          "rule Each:\n"
                                          "    each: Route as r\n"
                                          "    order by:\n"
                                          "        r.cost desc\n"
                                          "    limit: 2\n"
                                          "    on tick:\n"
                                          "        emit Done to r.from\n",
                                      "Each");
    CHECK(code.contains("Route>(registry)"));
    CHECK(code.contains("for (const auto& cactus_row : cactus_rows.rows())"));
    CHECK(code.contains("std::ranges::stable_sort(cactus_order"));
    CHECK(code.contains("cactus_row_key0(*cactus_row.second)"));
    CHECK(code.contains("cactus_row_tuples.resize(cactus_row_limit)"));
}

TEST_CASE("Codegen EnTT: relation tests and commands use the store", "[codegen-entt][relations]") {
    const auto code = emit_named_rule(relation_traits() +
                                          "rule Link:\n"
                                          "    pairs:\n"
                                          "        a: Tile\n"
                                          "        b: Tile\n"
                                          "    where:\n"
                                          "        not Route(a, _)\n"
                                          "        Route(b, a) or Route(_, b)\n"
                                          "    on tick:\n"
                                          "        add Route(a, b):\n"
                                          "            cost = 3\n"
                                          "        remove Route(b, _)\n"
                                          "        remove Route(a, b)\n",
                                      "Link");
    CHECK(code.contains("Route>(registry).has_from(a)"));
    CHECK(code.contains("Route>(registry).contains(b, a)"));
    CHECK(code.contains("Route>(registry).has_to(b)"));
    CHECK(code.contains("Route>(registry, cactus_gen_row_from"));
    CHECK(code.contains(".cost = 3;"));
    CHECK(code.contains(".erase_from(cactus_gen_row_from"));
    CHECK(code.contains(".erase(cactus_gen_row_from"));
    // Every relation command waits for the commit, so later tuples of the pass still see the old rows.
    CHECK(count_occurrences(code, "generated_queue_structural_command(") == 3);
}

TEST_CASE("Codegen EnTT: a two-sided limit walks the ordered tuples once, greedily",
          "[codegen-entt][relations][rule-limit]") {
    const auto code = emit_named_rule(limit_traits() +
                                          "rule Match:\n"
                                          "    pairs:\n"
                                          "        actor:\n"
                                          "            Actor\n"
                                          "        surface:\n"
                                          "            Surface\n"
                                          "    order by:\n"
                                          "        actor[Actor].ground - surface[Surface].code asc\n"
                                          "    limit: 1 per actor, 1 per surface\n"
                                          "    on tick:\n"
                                          "        actor[Actor].ground = surface[Surface].code\n",
                                      "Match");
    CHECK(code.contains("auto& cactus_part0 = cactus_part0_it->second;"));
    CHECK(code.contains("auto& cactus_part1 = cactus_part1_it->second;"));
    CHECK(code.contains(
        "if (cactus_part0.first >= cactus_part0.second || cactus_part1.first >= cactus_part1.second) { continue; }"));
    CHECK(code.contains("++cactus_part0.first;"));
    CHECK(code.contains("++cactus_part1.first;"));
    CHECK(code.contains("registry.get<::cactus_gen::Actor>(actor).ground ="));
}

// ── Derived relations ───────────────────────────────────────────────────────

static std::string derived_relation_source(const std::string& rules) {
    return relation_traits() +
           "relation Reach = closure(Route)\n"
           "relation Path = shortest(Route, by = cost)\n"
           "relation Group = components(Route)\n"
           "entity Home:\n"
           "    Tile\n" +
           rules;
}

TEST_CASE("Codegen EnTT: a to-keyed shortest binding looks up a per-goal cache", "[codegen-entt][relations][derived]") {
    const auto code = emit_named_rule(derived_relation_source("rule Follow:\n"
                                                              "    pairs:\n"
                                                              "        w: Walker\n"
                                                              "        r: Path\n"
                                                              "    where:\n"
                                                              "        r.to == w[Walker].tile\n"
                                                              "    on tick:\n"
                                                              "        emit Done to r.next\n"),
                                      "Follow");
    CHECK(code.contains("auto& cactus_rows = cactus::runtime::entt_backend::derived_relation<::cactus_gen::test::Path>(registry);"));
    CHECK(code.contains("cactus_rows.for_each_to(registry.get<const ::cactus_gen::Walker>(w).tile"));
    CHECK(code.contains("r.row.next"));
    CHECK_FALSE(code.contains("cactus_rows.rows()"));
    CHECK_FALSE(code.contains("order_of"));
}

TEST_CASE("Codegen EnTT: a keyed derived binding listed first keeps row order", "[codegen-entt][relations][derived]") {
    const auto code = emit_named_rule(derived_relation_source("rule Spread:\n"
                                                              "    pairs:\n"
                                                              "        r: Reach\n"
                                                              "        t: Tile\n"
                                                              "    where:\n"
                                                              "        r.from == t\n"
                                                              "    on tick:\n"
                                                              "        emit Done to r.to\n"),
                                      "Spread");
    CHECK(code.contains("cactus_rows.for_each_from(t"));
    CHECK(code.contains("cactus_rows.order_of(*cactus_tuple.second)"));
    CHECK_FALSE(code.contains("cactus_rows.rows()"));
}

TEST_CASE("Codegen EnTT: a unary keyed row domain looks its key up", "[codegen-entt][relations][derived]") {
    const auto code = emit_named_rule(derived_relation_source("rule Spread:\n"
                                                              "    each: Reach as r\n"
                                                              "    where:\n"
                                                              "        r.from == Home\n"
                                                              "    on tick:\n"
                                                              "        emit Done to r.to\n"),
                                      "Spread");
    CHECK(code.contains("cactus_rows.for_each_from("));
    CHECK_FALSE(code.contains("cactus_rows.rows()"));
}

TEST_CASE("Codegen EnTT: a components row domain walks every member", "[codegen-entt][relations][derived]") {
    const auto code = emit_named_rule(derived_relation_source("rule Members:\n"
                                                              "    each: Group as g\n"
                                                              "    on tick:\n"
                                                              "        emit Done to g.to\n"),
                                      "Members");
    CHECK(code.contains("derived_relation<::cactus_gen::test::Group>(registry);"));
    CHECK(code.contains("for (const auto& cactus_row : cactus_rows.rows())"));
}

TEST_CASE("Codegen EnTT: derived relation tests read the cache", "[codegen-entt][relations][derived]") {
    const auto code = emit_named_rule(derived_relation_source("rule Probe:\n"
                                                              "    pairs:\n"
                                                              "        a: Tile\n"
                                                              "        b: Tile\n"
                                                              "    where:\n"
                                                              "        Reach(a, b) or Path(a, _) or Group(_, b)\n"
                                                              "    on tick:\n"
                                                              "        emit Done to a\n"),
                                      "Probe");
    CHECK(code.contains("derived_relation<::cactus_gen::test::Reach>(registry).contains_by_from(a, b)"));
    CHECK(code.contains("derived_relation<::cactus_gen::test::Path>(registry).has_from(a)"));
    CHECK(code.contains("derived_relation<::cactus_gen::test::Group>(registry).has_to(b)"));
}

TEST_CASE("Codegen EnTT: derived rows name their source and own no store", "[codegen-entt][relations][derived]") {
    ProgramNode program;
    const auto decorated = full_pipeline(derived_relation_source(""), program);
    const auto code      = emit_relation_declarations(decorated);
    const auto path      = generated_struct(code, "Path");
    CHECK(path.contains("Derivation::Shortest;"));
    CHECK(path.contains("using Source = ::cactus_gen::test::Route;"));
    CHECK(path.contains("static std::int64_t source_cost(const Source& row) noexcept { return row.cost; }"));
    CHECK(path.contains("entt::entity next"));
    CHECK(path.contains("distance"));
    CHECK_FALSE(path.contains("operator=="));
    CHECK(generated_struct(code, "Group").contains("kFromOne = true"));
    CHECK(generated_struct(code, "Route").contains("friend bool operator==(const Route&, const Route&) = default;"));
    // The stored source comes first, so every derived row can name it.
    CHECK(code.find("struct Route {") < code.find("struct Path {"));
    CHECK(code.contains("connect_relation_ends<::cactus_gen::test::Route>"));
    CHECK_FALSE(code.contains("connect_relation_ends<::cactus_gen::test::Path>"));
    CHECK_FALSE(code.contains("::cactus_gen::test::Reach>(registry).compact()"));
}


TEST_CASE("Codegen EnTT: delegated scene transforms select the camera dimension",
          "[codegen-entt][dungeon-regression]") {
    const auto usage_for = [](const std::string& owner, const std::string& transform) {
        ProgramNode ast;
        EntityNode entity;
        entity.name               = "View";
        entity.resolved_entity_id = make_symbol_id(SymbolKind::Entity, owner, entity.name);
        entity.traits.push_back(
            ArchetypeTraitEntry{.trait_name        = "WorldTransform",
                                .resolved_trait_id = make_symbol_id(SymbolKind::Trait, transform, "WorldTransform")});
        ast.declarations.emplace_back(std::move(entity));
        DecoratedProgram program;
        program.ast         = &ast;
        program.module_name = "main";
        for (const auto* module : {"std.transform.flat", "std.transform.volume"}) {
            ResolvedTrait trait;
            trait.name         = "WorldTransform";
            trait.symbol_id    = make_symbol_id(SymbolKind::Trait, module, trait.name);
            trait.canonical_id = make_canonical_id(*trait.symbol_id);
            program.traits.emplace(trait.canonical_id, std::move(trait));
        }
        return EnttCodegenUtils::world_transform_usage(program);
    };
    const auto volume = usage_for("controls", "std.transform.volume");
    CHECK(volume.volume);
    CHECK_FALSE(volume.flat);
    const auto flat = usage_for("game.view", "std.transform.flat");
    CHECK(flat.flat);
    CHECK_FALSE(flat.volume);
    const auto standard = usage_for("std.editor", "std.transform.volume");
    CHECK_FALSE(standard.flat);
    CHECK_FALSE(standard.volume);
    const auto root = usage_for("main", "std.transform.flat");
    CHECK(root.flat);
    CHECK_FALSE(root.volume);
}

TEST_CASE("Codegen EnTT: runtime constants initialize inside their accessor",
          "[codegen-entt][dungeon-regression][lint]") {
    ProgramNode ast;
    const auto program =
        full_pipeline("const:\n    VALUES: list[int] = [1, 2, 3]\nfunc values() list[int]:\n    return VALUES\n", ast);
    const auto code = CppEnttCodegen::generate(program);
    CHECK(code.contains("inline const std::vector<int>& VALUES()"));
    CHECK(code.contains("static const std::vector<int> value = {1, 2, 3};"));
    CHECK(code.contains("return ::cactus_gen::test::VALUES();"));
}

TEST_CASE("Codegen EnTT: comparisons promote integer operands explicitly", "[codegen-entt][dungeon-regression][lint]") {
    ProgramNode ast;
    const auto program = full_pipeline("func above(value: int, bound: float) bool:\n    return value >= bound\n", ast);
    const auto code    = CppEnttCodegen::generate(program);
    CHECK(code.contains("(static_cast<float>(value) >= bound)"));
}

TEST_CASE("Codegen EnTT: queued string values remain movable", "[codegen-entt][dungeon-regression][lint]") {
    ProgramNode ast;
    const auto program = full_pipeline(
        "pub extern event frame:\n    dt: float\npub phase tick:\n    from:\n        frame\ntrait Label:\n    var "
        "text: string = \"\"\nentity A:\n    Label\nrule SetLabel:\n    each: Label\n    on tick:\n        add "
        "Label:\n            text = \"\"\n",
        ast);
    const auto body = generated_function(CppEnttCodegen::generate(program), "void set_label_on");
    CHECK_FALSE(body.contains("const decltype("));
    CHECK_FALSE(body.contains(" = \"\";"));
    CHECK(body.contains("decltype("));
}

TEST_CASE("Codegen EnTT: string match values use owning string locals", "[codegen-entt][dungeon-regression][lint]") {
    ProgramNode ast;
    const auto program = full_pipeline(
        "pub event tick\nenum Mode:\n    A\n    B\ntrait Label:\n    var mode: Mode = Mode.A\n    var text: string = "
        "\"\"\nentity A:\n    Label\nrule Show:\n    each: Label as label\n    on tick:\n        let heading = match "
        "label.mode:\n            Mode.A => \"first\"\n            Mode.B => \"second\"\n        label.text = "
        "heading\n",
        ast);
    const auto body = generated_function(CppEnttCodegen::generate(program), "void show_on");
    CHECK(body.contains("std::string heading ="));
    CHECK_FALSE(body.contains("auto heading ="));
}

TEST_CASE("Codegen EnTT: an unconditional reduced keep has no boolean literal guard",
          "[codegen-entt][dungeon-regression][lint]") {
    const std::string source =
        "pub extern event frame:\n    dt: float\npub phase tick:\n    from:\n        frame\ntrait Owner\ntrait "
        "Item\ntrait Total:\n    let count: int = 0\nentity A:\n    Owner\ngroup totals:\n    phase: tick\nrule "
        "Count:\n    pairs:\n        owner: Owner\n        item: Item\n    group: totals\n    reduce per owner:\n      "
        "  n = count()\n    keep Total on owner if true:\n        count = n\n";
    const auto body = emit_named_rule(source, "Count");
    CHECK_FALSE(body.contains("if (!true)"));
    CHECK(body.contains("apply_keep_block<"));
}

TEST_CASE("Codegen EnTT: a keep pass queues one command", "[codegen-entt][keep]") {
    const std::string prelude = R"(pub extern event frame:
    dt: float
pub phase tick:
    from:
        frame
trait Tile:
    let x: int = 0
trait Near
relation Next:
    from: Tile
    to: Tile
entity A:
    Tile
group links:
    phase: tick
)";
    const auto count = [](const std::string& body, const std::string& text) {
        std::size_t found = 0;
        for (auto at = body.find(text); at != std::string::npos; at = body.find(text, at + 1)) {
            ++found;
        }
        return found;
    };
    SECTION("relation keep") {
        const auto body = emit_named_rule(prelude + R"(rule Links:
    pairs:
        a: Tile
        b: Tile
    group: links
    where:
        b[Tile].x == a[Tile].x + 1
    keep Next(a, b)
)",
                                          "Links");
        CHECK(count(body, "generated_queue_structural_command") == 1);
        CHECK(body.contains("cactus_kept_rows.push_back({.from = a, .to = b, .row = cactus_row_value});"));
        CHECK(body.contains("apply_relation_keep_run(registry, cactus_keep_run)"));
        CHECK_FALSE(body.contains("keep_relation_row"));
    }
    SECTION("trait keep") {
        const auto body = emit_named_rule(prelude + R"(rule Close:
    pairs:
        a: Tile
        b: Tile
    group: links
    where:
        b[Tile].x == a[Tile].x + 1
    keep Near on a
)",
                                          "Close");
        CHECK(count(body, "generated_queue_structural_command") == 1);
        CHECK(body.contains("apply_keep_block<"));
        CHECK_FALSE(body.contains("Kind::Remove"));
    }
}

TEST_CASE("Codegen EnTT: only a keep of a ranged trait checks its values", "[codegen-entt][keep][ranged-fields]") {
    const std::string source = R"(pub extern event frame:
    dt: float
pub phase tick:
    from:
        frame
trait Unit:
    var n: int = 0
trait Level:
    let value: int in range(0, 4)
trait Star:
    let points: int in range(0, 4) = 2
trait Plain:
    let value: int = 0
entity A:
    Unit
group facts:
    phase: tick
rule Ranged:
    each: Unit as u
    group: facts
    keep Level:
        value = u.n
rule Defaults:
    each: Unit as u
    group: facts
    keep Star
rule Unranged:
    each: Unit as u
    group: facts
    keep Plain:
        value = u.n
)";
    const auto ranged = emit_named_rule(source, "Ranged");
    CHECK(ranged.contains("(registry, cactus_kept_block, cactus_leaving_block, [](const entt::registry& "));
    CHECK(ranged.contains("check_ranges_level("));
    CHECK(emit_named_rule(source, "Defaults").contains("check_ranges_star("));
    const auto plain = emit_named_rule(source, "Unranged");
    CHECK(plain.contains("(registry, cactus_kept_block, cactus_leaving_block);"));
    CHECK_FALSE(plain.contains("check_ranges_"));
}

TEST_CASE("Codegen EnTT: a keep of a clamped trait projects the value it builds", "[codegen-entt][keep][clamped]") {
    const std::string source = R"(pub extern event frame:
    dt: float
pub phase tick:
    from:
        frame
trait Unit:
    var n: int = 0
trait Heat:
    var level: int clamped(min = 0, max = 4) = 0
trait Tank:
    let cap: int = 4
    var fill: int clamped(max = cap) = 0
trait Plain:
    var level: int = 0
entity A:
    Unit
group facts:
    phase: tick
rule Constant:
    each: Unit as u
    group: facts
    keep Heat:
        level = u.n
rule Bounded:
    each: Unit as u
    group: facts
    keep Tank:
        fill = u.n
rule Free:
    each: Unit as u
    group: facts
    keep Plain:
        level = u.n
)";
    const std::string unchecked = "(registry, cactus_kept_block, cactus_leaving_block);";
    const auto constant         = emit_named_rule(source, "Constant");
    CHECK(constant.contains("cactus_value.level = cactus::runtime::clamp_field(cactus_value.level, 0, 4, true);"));
    CHECK(constant.contains(unchecked));
    const auto bounded = emit_named_rule(source, "Bounded");
    CHECK(bounded.contains("cactus_value.fill = cactus::runtime::clamp_field(cactus_value.fill, "));
    CHECK(bounded.contains("cactus_value.cap, false);"));
    CHECK(bounded.contains("check_ranges_tank("));
    CHECK_FALSE(bounded.contains(unchecked));
    const auto free = emit_named_rule(source, "Free");
    CHECK(free.contains(unchecked));
    CHECK_FALSE(free.contains("clamp_field"));
}

TEST_CASE("Codegen EnTT: reduced and kept pair passes fold only the plan's tuples", "[codegen-entt][planned-fold]") {
    const std::string prelude = R"(pub extern event frame:
    dt: float
pub phase tick:
    from:
        frame
trait Board:
    let size: int = 4
trait Tile:
    let board: entity_id
    let x: int in range(0, board[Board].size)
    let z: int in range(0, board[Board].size)
    var n: int = 0
trait Heart
trait Probe:
    var x: float = 0.0
    var z: float = 0.0
    var n: int = 0
trait Connected
relation Link:
    from: Tile
    to: Tile
relation Reach = closure(Link)
entity Field:
    Board
entity A:
    Heart
    Tile:
        board = Field
entity P:
    Probe
group links:
    phase: tick
)";
    const auto product = [](const std::string& body, const std::string& left, const std::string& right) {
        return body.contains("for (auto " + left + " : " + left + "_snapshot) {\n        for (auto " + right + " : " +
                             right + "_snapshot) {");
    };
    SECTION("union witness") {
        const auto body = emit_named_rule(prelude + R"(rule Connect:
    pairs:
        heart:
            Tile
            Heart
        tile: Tile
    group: links
    where:
        tile == heart or Reach(heart, tile)
    keep Connected on tile
)",
                                          "Connect");
        CHECK_FALSE(product(body, "heart", "tile"));
        CHECK(body.contains("relation_partners<true>"));
        CHECK(body.contains("cactus_fold(heart, tile);"));
    }
    SECTION("relation-rows count") {
        const auto body = emit_named_rule(prelude + R"(rule Count:
    pairs:
        a: Tile
        b: Tile
    where:
        Link(a, b)
    reduce per a:
        n = count()
    on tick:
        a[Tile].n = n
)",
                                          "Count");
        CHECK_FALSE(product(body, "a", "b"));
        CHECK(body.contains("relation_partners<true>"));
    }
    SECTION("grid-region count") {
        const auto body = emit_named_rule(prelude + R"(rule Look:
    pairs:
        probe: Probe as p
        tile: Tile as cell
    where:
        (p.x - cell.x - 0.5) * (p.x - cell.x - 0.5) + (p.z - cell.z - 0.5) * (p.z - cell.z - 0.5) <= 2.0
    reduce per probe:
        n = count()
    on tick:
        p.n = n
)",
                                          "Look");
        CHECK_FALSE(product(body, "probe", "tile"));
        CHECK(body.contains("DenseKeyIndex<2>"));
    }
}

TEST_CASE("Codegen EnTT: equality-planned passes check only the residual where", "[codegen-entt][residual]") {
    const std::string prelude = R"(pub extern event frame:
    dt: float
pub phase tick:
    from:
        frame
pub event Touch
trait Board:
    let size: int = 4
trait Tile:
    let board: entity_id
    let x: int in range(0, board[Board].size)
    let z: int in range(0, board[Board].size)
    var weight: int = 0
    var n: int = 0
relation Next:
    from: Tile
    to: Tile
entity Field:
    Board
entity A:
    Tile:
        board = Field
group links:
    phase: tick
)";
    // The lambda named by `prefix`, from its declaration to its closing brace.
    const auto lambda = [](const std::string& body, const std::string& prefix) {
        const auto start = body.find("auto " + prefix);
        REQUIRE(start != std::string::npos);
        return body.substr(start, body.find("\n    };\n", start) - start);
    };
    SECTION("a single key leaves the other conjuncts") {
        const auto body = emit_named_rule(prelude + R"(rule Step:
    pairs:
        a: Tile
        b: Tile
    where:
        b[Tile].x == a[Tile].x + 1 and b[Tile].weight > a[Tile].weight
    on tick:
        emit Touch to a
)",
                                          "Step");
        const auto planned = lambda(body, "cactus_gen_pair_planned");
        CHECK(planned.contains(".weight >"));
        CHECK_FALSE(planned.contains(".x =="));
        // Each binding's trait is read once, before the guard.
        CHECK(planned.contains("const auto& cactus_read_a_0 = registry.get<const"));
        CHECK(planned.contains("cactus_read_b_0.weight > cactus_read_a_0.weight"));
        // Recipient tuples come from the full snapshot and still check every conjunct.
        const auto full = lambda(body, "cactus_gen_pair_body");
        CHECK(full.contains(".x =="));
    }
    SECTION("a union of equality branches leaves nothing to check") {
        const auto body = emit_named_rule(prelude + R"(rule Links:
    pairs:
        a: Tile
        b: Tile
    group: links
    where:
        b[Tile].board == a[Tile].board
        (b[Tile].x == a[Tile].x + 1 and b[Tile].z == a[Tile].z) or (b[Tile].z == a[Tile].z + 1 and b[Tile].x == a[Tile].x)
    keep Next(a, b)
)",
                                          "Links");
        const auto planned = lambda(body, "cactus_gen_pair_planned");
        CHECK_FALSE(planned.contains("cactus_admitted"));
        CHECK(body.contains("merge_equality_candidates"));
        // The lookup keys read the outer tile once per entity.
        const auto loop = body.substr(body.find("for (const auto a : a_snapshot) {"));
        CHECK(loop.find("registry.get<const") == loop.find("const auto& cactus_read_a_0 = registry.get<const") +
                                                     std::string("const auto& cactus_read_a_0 = ").size());
    }
    SECTION("a branch with a non-key atom is checked") {
        const auto body = emit_named_rule(prelude + R"(rule Links:
    pairs:
        a: Tile
        b: Tile
    group: links
    where:
        (b[Tile].x == a[Tile].x + 1 and b[Tile].z == a[Tile].z) or (b[Tile].x == a[Tile].x and b[Tile].z == a[Tile].z and b[Tile].weight > 0)
    keep Next(a, b)
)",
                                          "Links");
        CHECK_FALSE(body.contains("cactus_gen_pair_planned"));
    }
    SECTION("an equality fold checks only the residual") {
        const auto body = emit_named_rule(prelude + R"(rule Count:
    pairs:
        a: Tile
        b: Tile
    where:
        b[Tile].x == a[Tile].x
        b[Tile].weight > 0
    reduce per a:
        n = count()
    on tick:
        a[Tile].n = n
)",
                                          "Count");
        const auto fold = lambda(body, "cactus_fold");
        CHECK(fold.contains("cactus_read_b_0.weight > 0"));
        CHECK_FALSE(fold.contains(".x =="));
    }
}

TEST_CASE("Codegen EnTT: spatial passes check their whole where", "[codegen-entt][residual]") {
    const auto body = emit_named_rule(R"(pub extern event frame:
    dt: float
pub phase tick:
    from:
        frame
pub event Touch
trait Dot:
    var x: float = 0.0
    var r: float = 1.0
entity A:
    Dot
rule Touching:
    pairs:
        a: Dot
        b: Dot
    where:
        (a[Dot].x - b[Dot].x) * (a[Dot].x - b[Dot].x) <= a[Dot].r * a[Dot].r
    on tick:
        emit Touch to a
)",
                                      "Touching");
    CHECK_FALSE(body.contains("cactus_gen_pair_planned"));
    CHECK(body.contains("cactus_admitted"));
}

TEST_CASE("Codegen EnTT: leading returning trait matches share their guard",
          "[codegen-entt][dungeon-regression][lint]") {
    ProgramNode ast;
    const auto program = full_pipeline(
        "pub event tick\ntrait First\ntrait Second\ntrait Result:\n    var hits: int = 0\nentity A:\n    Result\nrule "
        "Choose:\n    each: Result as result\n    on tick:\n        match self:\n            First =>\n                "
        "return\n            Second =>\n                return\n            _ =>\n                result.hits += 1\n",
        ast);
    const auto body = generated_function(CppEnttCodegen::generate(program), "void choose_on");
    CHECK(body.contains("|| registry.all_of<"));
    const auto start = body.find("if (registry.valid(");
    REQUIRE(start != std::string::npos);
    const auto match = body.substr(start, body.find("};", start) - start);
    CHECK_FALSE(match.contains("else"));
}

TEST_CASE("Codegen EnTT: negated compound branches name their predicate", "[codegen-entt][dungeon-regression][lint]") {
    ProgramNode ast;
    const auto program = full_pipeline(
        "pub event tick\ntrait Gate:\n    var a: bool = false\n    var b: bool = false\n    var hits: int = 0\nentity "
        "A:\n    Gate\nrule Guard:\n    each: Gate as g\n    on tick:\n        let cactus_admitted = g.a\n        if "
        "not (cactus_admitted or g.b):\n            "
        "g.hits += 1\n",
        ast);
    const auto body      = generated_function(CppEnttCodegen::generate(program), "void guard_on");
    const auto predicate = extract_temp_name(body, "cactus_gen_admitted_");
    CHECK(body.contains("const bool " + predicate + " = (cactus_admitted || g.b); !" + predicate));
    CHECK_FALSE(body.contains("if (!("));
}

TEST_CASE("Codegen EnTT: restore dispatch size stays bounded as trait count grows",
          "[codegen-entt][dungeon-regression][lint]") {
    const auto restore_size = [](int count) {
        std::string source;
        for (int index = 0; index < count; ++index) {
            source += "trait Fact" + std::to_string(index) + ":\n    persist var value: int = 0\n";
        }
        source += "entity A:\n";
        for (int index = 0; index < count; ++index) {
            source += "    Fact" + std::to_string(index) + "\n";
        }
        ProgramNode ast;
        auto program        = full_pipeline(source, ast);
        program.module_name = "test";
        for (auto& [name, trait] : program.traits) {
            trait.module_name = "test";
            trait.symbol_id   = make_symbol_id(SymbolKind::Trait, "test", trait.name);
        }
        const auto function =
            generated_function(CppEnttCodegen::generate(program), "inline void generated_restore_node_traits(");
        return std::ranges::count(function, '\n');
    };
    const auto small = restore_size(1);
    CHECK(restore_size(80) <= small + 10);
}

TEST_CASE("Codegen EnTT: a dependent keep rule runs in its commit round, not in the phase dispatch",
          "[codegen-entt][rule-keep][keep-depth]") {
    ProgramNode program;
    const auto decorated = full_pipeline("extern event frame:\n"
                                         "    dt: float\n"
                                         "phase fixed_tick:\n"
                                         "    from:\n"
                                         "        frame\n"
                                         "group contacts:\n"
                                         "    phase: fixed_tick\n"
                                         "trait Body:\n"
                                         "    var x: float = 0.0\n"
                                         "trait A\n"
                                         "trait B\n"
                                         "rule AFact:\n"
                                         "    each: Body as b\n"
                                         "    group: contacts\n"
                                         "    where:\n"
                                         "        b.x < 30.0\n"
                                         "    keep A\n"
                                         "rule BFact:\n"
                                         "    each:\n"
                                         "        Body\n"
                                         "        A\n"
                                         "    group: contacts\n"
                                         "    keep B\n"
                                         "entity One:\n"
                                         "    Body\n",
                                         program);
    const auto code     = CppEnttCodegen::generate(decorated);
    const auto dispatch = generated_function(code, "void generated_dispatch_phase(entt::registry& registry, const");
    CHECK(dispatch.contains("a_fact_on(registry, phase);"));
    CHECK_FALSE(dispatch.contains("b_fact_on(registry, phase);"));
    const auto round = generated_function(code, "void generated_keep_round(entt::registry& registry, const");
    CHECK(round.contains("case 1:"));
    CHECK(round.contains("b_fact_on(registry, phase);"));
    CHECK_FALSE(round.contains("a_fact_on(registry, phase);"));
    CHECK(code.contains("activation.keep_rounds = {.depth = 1, .run = "));
    // Every keep rule run is counted, in its group's place and in its round.
    CHECK(count_occurrences(code, "keep level: ") == 2);
}

// Links `root` with the real stdlib and the given modules, and generates its C++.
static std::string linked_codegen(const std::string& case_name,
                                  const std::map<std::string, std::string>& modules,
                                  const std::string& root) {
    auto linked = cactus_test::link_sources(
        std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "codegen_entt_linked" / case_name, modules, root);
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    REQUIRE(linked.program.has_value());
    linked.program->module_name = root;
    return CppEnttCodegen::generate(*linked.program);
}

TEST_CASE("Codegen EnTT: rules of two modules with one name get their own functions",
          "[codegen-entt][canonical-identity]") {
    const std::string rule = "pub trait Count:\n"
                             "    var n: int = 0\n"
                             "rule Step:\n"
                             "    each: Count as c\n"
                             "    on core.tick:\n"
                             "        c.n += 1\n";
    const auto code        = linked_codegen("same_rule_names",
                                     {{"left", "module left\nuse std.core as core\n" + rule},
                                      {"right", "module right\nuse std.core as core\n" + rule},
                                      {"both",
                                       "module both\nuse left as left\nuse right as right\n"
                                       "entity A:\n    left.Count\n"
                                       "entity B:\n    right.Count\n"}},
                                     "both");
    CHECK(code.contains("void left_step_on(entt::registry& registry"));
    CHECK(code.contains("void right_step_on(entt::registry& registry"));
    CHECK_FALSE(code.contains("void step_on(entt::registry& registry"));
}

// A sprite next to a mesh; both data traits are named Renderer. `extra` adds use lines.
static std::string sprites_and_meshes_source(const std::string& extra = "") {
    return R"(module sprites_and_meshes

use std.math.quat as quat
use std.transform.flat as tf
use std.transform.volume as tv
use std.render.sprites as sprites
use std.render.meshes as meshes
)" + extra + R"(
asset Ground: texture = "ground.png"
asset CubeMesh: mesh = "cube.mesh"
asset CubeMaterial: material = "cube.mat"

pub entity Sprite:
    tf.WorldTransform
    sprites.Renderer:
        texture = Ground

pub entity Cube:
    tv.WorldTransform:
        rotation = quat.identity()
    meshes.Renderer:
        mesh = CubeMesh
        material = CubeMaterial
)";
}

TEST_CASE("Codegen EnTT: drawing rules take their place among the standard renderers",
          "[codegen-entt][drawing-rules]") {
    const auto example = std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / "examples" / "drawing_rules.cactus";
    cactus_test::ProgramPipeline pipeline(std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "codegen_entt_linked" /
                                          "drawing_rules_example");
    auto linked = pipeline.link(example);
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    linked.program->module_name = "drawing_rules";
    const auto code = CppEnttCodegen::generate(*linked.program);
    // Six rules of the example, and the stdlib DrawShapes; the example has no line, so no DrawLines.
    CHECK(count_occurrences(code, "kVertexShader = R\"GLSL(") == 7);
    CHECK(count_occurrences(code, "kFragmentShader = R\"GLSL(") == 7);
    CHECK_FALSE(code.contains("draw_lines_draw"));
    const auto dispatch = without_linearization_harness(generated_function(
        code, "void generated_dispatch_phase(entt::registry& registry, const ::cactus_gen::stdlib::core::RenderPhase&"));
    const auto shapes  = dispatch.find("draw_shapes_draw(registry);");
    const auto fire    = dispatch.find("fire_draw(registry);");
    const auto beams   = dispatch.find("beams_draw(registry);");
    const auto corners = dispatch.find("corners_draw");
    REQUIRE(shapes != std::string::npos);
    REQUIRE(fire != std::string::npos);
    REQUIRE(beams != std::string::npos);
    REQUIRE(corners != std::string::npos);
    CHECK(shapes < fire);
    CHECK(fire < beams);
    CHECK(beams < corners);
    // Corners is ordered after the window-space labels, so it draws after them.
    CHECK(dispatch.contains("defer_drawing_rule("));
    CHECK_FALSE(dispatch.contains("defer_drawing_rule(::cactus_gen::detail::fire_draw"));
}

TEST_CASE("Codegen EnTT: sprite and mesh renderers each read their own module's Renderer",
          "[codegen-entt][stdlib][mixed-module-extern-rules]") {
    const auto code =
        linked_codegen("sprites_and_meshes", {{"sprites_and_meshes", sprites_and_meshes_source()}}, "sprites_and_meshes");
    const auto mesh = generated_function(code, "void mesh_renderer_tick(");
    REQUIRE(!mesh.empty());
    CHECK(mesh.contains("::cactus_gen::stdlib::render::meshes::Renderer"));
    CHECK(!mesh.contains("::cactus_gen::stdlib::render::sprites::Renderer"));
    // The sprite drawing rule walks its own module's Renderer; its shader text breaks generated_function's brace matching.
    CHECK(code.contains("creation_ordered_storage<::cactus_gen::stdlib::render::sprites::Renderer>(registry)"));
}

TEST_CASE("Codegen EnTT: a trait that shares a stdlib trait's short name never enters an extern rule",
          "[codegen-entt][stdlib][mixed-module-extern-rules]") {
    // Every short name a backend-implemented extern rule reads, declared again in another module.
    std::string shadows = "module shadows\n";
    for (const auto* name :
         {"Renderer",     "BillboardRenderer", "PointLight",     "DirectionalLight", "TextLabel",  "ScreenLabel",
          "ModelRenderer",  "ModelAnimator",    "ModelPlayback", "AnimationCue",
          "LocalTransform", "WorldTransform",  "Volume",           "VolumeRenderer", "Cell",
          "Cutaway",      "TextureFlipbook",   "ScreenSize",     "ComputedLayout",   "Visual",     "Panel",
          "Text",         "Image",             "Button",         "FrameAnimation",   "PointerState", "Node"}) {
        shadows += std::string("pub trait ") + name + ":\n    var shadow: int = 0\n";
    }
    const std::string root = sprites_and_meshes_source("use std.render.shapes as shapes\n"
                                                       "use std.render.models as models\n"
                                                       "use std.render.text as text\n"
                                                       "use std.voxel.volume as voxels\n"
                                                       "use std.ui as ui\n"
                                                       "use std.camera.viewport as vp\n"
                                                       "use shadows as sh\n") +
                             "\npub entity Mark:\n"
                             "    sh.Renderer\n";
    const auto code = linked_codegen(
        "shadowed_extern_traits", {{"sprites_and_meshes", root}, {"shadows", shadows}}, "sprites_and_meshes");
    const auto systems_begin = code.find("// ── Systems");
    const auto systems_end   = code.find("// ── Event Dispatcher");
    REQUIRE(systems_begin != std::string::npos);
    REQUIRE(systems_end != std::string::npos);
    const auto systems = code.substr(systems_begin, systems_end - systems_begin);
    CHECK(systems.contains("render_volumes_tick("));
    CHECK(!systems.contains("::cactus_gen::shadows::"));
}

TEST_CASE("Codegen EnTT: flat and volume extern rules both run in a program that links both kinds",
          "[codegen-entt][stdlib][mixed-module-extern-rules][phase-runtime]") {
    const auto code = linked_codegen("both_transform_kinds",
                                     {{"sprites_and_meshes", sprites_and_meshes_source("use std.render.text as text\n")}},
                                     "sprites_and_meshes");
    const std::string flat_ns   = "cactus_gen::detail::stdlib::transform::flat";
    const std::string volume_ns = "cactus_gen::detail::stdlib::transform::volume";
    CHECK(code.contains("namespace " + flat_ns + " {\nvoid transform_propagation_tick(entt::registry& registry) {"));
    CHECK(code.contains("namespace " + volume_ns + " {\nvoid transform_propagation_tick(entt::registry& registry) {"));
    const auto dispatch = without_linearization_harness(generated_function(
        code, "void generated_dispatch_phase(entt::registry& registry, const ::cactus_gen::stdlib::core::LateTickPhase&"));
    CHECK(count_occurrences(dispatch, "::" + flat_ns + "::transform_propagation_tick(registry);") == 1);
    CHECK(count_occurrences(dispatch, "::" + volume_ns + "::transform_propagation_tick(registry);") == 1);
    const auto text_2d = generated_function(code, "void text_renderer2_d_tick(");
    const auto text_3d = generated_function(code, "void text_renderer3_d_tick(");
    CHECK(text_2d.contains("submit_text_2d("));
    CHECK(text_3d.contains("submit_text_3d("));
}

namespace {

cactus_test::LinkedProgram linked_projected_read() {
    const auto fixture =
        std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / "tests" / "fixtures" / "perf" / "perf_projected_read.cactus";
    cactus_test::ProgramPipeline pipeline(std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "codegen_entt_linked" /
                                          "projected_read");
    auto linked = pipeline.link(fixture);
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    linked.program->module_name = "perf_projected_read";
    return linked;
}

constexpr const char* kCopyCpp = "::cactus_gen::perf_projected_read::Copy";

}  // namespace

TEST_CASE("Codegen EnTT: a fused projector has no function and no call in either dispatch branch",
          "[codegen-entt][projection-fusion]") {
    const auto linked = linked_projected_read();
    REQUIRE(linked.program->fusable.size() == 1);
    const auto code = CppEnttCodegen::generate(*linked.program);
    CHECK_FALSE(code.contains("void mirror_on("));
    CHECK_FALSE(code.contains("mirror_on(registry"));
    const auto tick = generated_function(
        code, "void generated_dispatch_phase(entt::registry& registry, const ::cactus_gen::stdlib::core::TickPhase&");
    CHECK_FALSE(tick.contains("mirror"));
    CHECK(code.contains("inline ::cactus_gen::perf_projected_read::Copy mirror_fused("));
}

TEST_CASE("Codegen EnTT: a fused reader visits stored and plain rows, and computes the plain value",
          "[codegen-entt][projection-fusion]") {
    const auto linked = linked_projected_read();
    const auto code   = CppEnttCodegen::generate(*linked.program);
    const auto reader = generated_function(code, "void collect_on(");
    // No other rule projects Copy, so only the projector's domain is a source.
    CHECK(reader.contains("registry.view<::cactus_gen::perf_projected_read::Out, ::cactus_gen::perf_projected_read::Src>"
                          "(entt::exclude<::cactus_gen::perf_projected_read::Direct>)"));
    CHECK(reader.contains("mirror_fused(perf_projected_read_src_comp)"));
    CHECK_FALSE(code.contains(std::string("project_trait<") + kCopyCpp + ">"));
    CHECK_FALSE(reader.contains(std::string("registry.view<") + kCopyCpp));
}

TEST_CASE("Codegen EnTT: without fusion the projector stores its projection", "[codegen-entt][projection-fusion]") {
    auto linked = linked_projected_read();
    linked.program->fusable.clear();
    const auto code = CppEnttCodegen::generate(*linked.program);
    CHECK(code.contains("void mirror_on("));
    CHECK(code.contains(std::string("::cactus::runtime::entt_backend::project_trait<") + kCopyCpp + ">(registry, entity)"));
}

TEST_CASE("Codegen EnTT: a drawing rule reads the plain picture from both sources in one walk",
          "[codegen-entt][projection-fusion][drawing-rules]") {
    const auto example =
        std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / "examples" / "stdlib-fixtures" / "flat_renderers.cactus";
    cactus_test::ProgramPipeline pipeline(std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "codegen_entt_linked" /
                                          "flat_renderers_fused");
    auto linked = pipeline.link(example);
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    linked.program->module_name = "flat_renderers";
    REQUIRE(linked.program->fusable.size() == 2);
    const auto code    = CppEnttCodegen::generate(*linked.program);
    // The shaders inside the function end in `}` lines, so cut at the batch's end instead.
    const auto start   = code.find("void draw_sprites_draw(entt::registry& registry) {");
    REQUIRE(start != std::string::npos);
    const auto sprites = code.substr(start, code.find("end_drawing_rule(cactus_batch);", start) - start);
    // The draw walks once; a second walk gathers key rows only when layers came out of order.
    CHECK(count_occurrences(sprites, "cactus_walk.reach()") == 2);
    CHECK_FALSE(sprites.contains("cactus_fused_rows"));
    CHECK(count_occurrences(sprites, "cactus_keyed.push_back(") == 1);
    CHECK(sprites.contains("cactus_pool_flat_drawn_pose_comp.contains(entity)"));
    CHECK(sprites.contains("plain_pose_fused(cactus_pool_flat_world_transform_comp.get(entity))"));
    CHECK_FALSE(code.contains("void plain_pose_on("));
    CHECK_FALSE(code.contains("void plain_color_on("));
}

namespace {

// Every stdlib extern rule that writes, and a delta reader of each written field when `readers` is set.
std::string stdlib_extern_writes_source(bool readers) {
    std::string source = "module extern_writes\n"
                         "use std.core\n"
                         "use std.transform.volume as tv\n"
                         "use std.physics.volume as phys\n"
                         "use std.render.models as models\n"
                         "use std.camera.viewport as vp\n"
                         "use std.pointer as pointer\n"
                         "use std.ui as ui\n"
                         "trait Seen:\n"
                         "    var height: float = 0.0\n"
                         "    var time: float = 0.0\n"
                         "    var playing: bool = false\n"
                         "    var width: float = 0.0\n"
                         "    var hovered: bool = false\n"
                         "    var pressed: bool = false\n"
                         "asset Box: model = \"box.glb\"\n"
                         "entity Prop:\n"
                         "    tv.LocalTransform\n"
                         "    tv.WorldTransform\n"
                         "    Seen\n"
                         "entity Puppet:\n"
                         "    tv.WorldTransform\n"
                         "    models.ModelRenderer:\n"
                         "        model = Box\n"
                         "    models.ModelAnimator\n"
                         "    Seen\n"
                         "entity Gauge:\n"
                         "    vp.ScreenSize\n"
                         "    Seen\n"
                         "entity Spot:\n"
                         "    pointer.PointerState\n"
                         "    Seen\n";
    if (!readers) {
        return source;
    }
    return source + "rule Lift:\n"
                    "    each: Seen as s, tv.WorldTransform as w\n"
                    "    on tick:\n"
                    "        s.height = w.position.y + w.scale.x + w.rotation.x\n"
                    "rule Watch:\n"
                    "    each: Seen as s, models.ModelAnimator as a\n"
                    "    on tick:\n"
                    "        s.time = a.time\n"
                    "        s.playing = a.playing\n"
                    "rule Measure:\n"
                    "    each: Seen as s, vp.ScreenSize as screen\n"
                    "    on tick:\n"
                    "        s.width = screen.size.x\n"
                    "rule Point:\n"
                    "    each: Seen as s, pointer.PointerState as p\n"
                    "    on tick:\n"
                    "        s.hovered = p.hovered\n"
                    "        s.pressed = p.pressed\n";
}

// True when a call of `callee` is followed by a touch of a whole feed slot.
bool touches_slot_after(const std::string& code, const std::string& callee) {
    static const std::regex whole_touch(R"(\(registry\);\n\s*cactus::runtime::entt_backend::generated_change_feeds\(registry\)\.touch\(\d+U?\);)");
    for (auto at = code.find(callee + "(registry);"); at != std::string::npos;
         at = code.find(callee + "(registry);", at + 1)) {
        if (std::regex_search(code.begin() + static_cast<std::ptrdiff_t>(at + callee.size()), code.end(), whole_touch,
                              std::regex_constants::match_continuous)) {
            return true;
        }
    }
    return false;
}

}  // namespace

TEST_CASE("Codegen EnTT: stdlib extern rules report each entity whose written field changed",
          "[codegen-entt][stdlib][extern-writes]") {
    const auto code = linked_codegen("stdlib_extern_writes", {{"extern_writes", stdlib_extern_writes_source(true)}},
                                     "extern_writes");
    const std::vector<std::pair<std::string, std::vector<std::string>>> bodies{
        {"transform_propagation_tick", {"WorldTransform.position", "WorldTransform.rotation", "WorldTransform.scale"}},
        {"follow_bodies_tick", {"WorldTransform.position", "WorldTransform.rotation", "WorldTransform.scale"}},
        {"model_animation_tick", {"ModelAnimator.time", "ModelAnimator.playing"}},
        {"measure_screen_tick", {"ScreenSize.size"}},
        {"route_pointer_tick", {"PointerState.hovered", "PointerState.pressed"}},
    };
    for (const auto& [callee, fields] : bodies) {
        CAPTURE(callee);
        // The program links flat transforms too; only volume ones are read.
        const auto prefix = callee == "transform_propagation_tick" ? "transform::volume {\n" : "";
        const auto body   = generated_function(code, prefix + ("void " + callee + "(entt::registry& registry)"));
        REQUIRE_FALSE(body.empty());
        for (const auto& field : fields) {
            CAPTURE(field);
            CHECK(body.contains("touch_changed_field("));
            CHECK(body.contains("\"" + field + "\""));
        }
        CHECK_FALSE(touches_slot_after(code, callee));
    }
}

TEST_CASE("Codegen EnTT: stdlib extern bodies compare nothing when no reader follows their fields",
          "[codegen-entt][stdlib][extern-writes]") {
    const auto code = linked_codegen("stdlib_extern_writes_unread",
                                     {{"extern_writes", stdlib_extern_writes_source(false)}}, "extern_writes");
    for (const auto* callee : {"transform_propagation_tick", "follow_bodies_tick", "model_animation_tick",
                               "measure_screen_tick", "route_pointer_tick"}) {
        CAPTURE(callee);
        const auto body = generated_function(code, std::string("void ") + callee + "(entt::registry& registry)");
        REQUIRE_FALSE(body.empty());
        CHECK_FALSE(body.contains("assign_changed("));
        CHECK_FALSE(body.contains("touch"));
    }
}

TEST_CASE("Codegen EnTT: storage changes and projections mark no whole slot", "[codegen-entt][storage-writes]") {
    const auto code = linked_codegen("storage_writes",
                                     {{"transitions",
                                       "module transitions\n"
                                       "use std.core\n"
                                       "state Order:\n"
                                       "    Held\n"
                                       "    Attack:\n"
                                       "        var target: entity_id\n"
                                       "trait Unit:\n"
                                       "    var go: bool = false\n"
                                       "trait Ready\n"
                                       "trait Waiting\n"
                                       "trait Primed\n"
                                       "trait Glow:\n"
                                       "    var level: float = 0.0\n"
                                       "trait Lit\n"
                                       "entity A:\n"
                                       "    Unit\n"
                                       "    Order.Held\n"
                                       "group facts:\n"
                                       "    phase: tick\n"
                                       "rule Apply:\n"
                                       "    each: Unit as u, Order.Held\n"
                                       "    on tick:\n"
                                       "        if u.go:\n"
                                       "            add Order.Attack:\n"
                                       "                target = self\n"
                                       "rule Mark:\n"
                                       "    each: Unit as u\n"
                                       "    on tick:\n"
                                       "        if u.go:\n"
                                       "            add Ready\n"
                                       "        else:\n"
                                       "            remove Ready\n"
                                       "rule Shine:\n"
                                       "    each: Unit as u\n"
                                       "    on tick:\n"
                                       "        project Glow:\n"
                                       "            level = if u.go: 1.0 else: 0.0\n"
                                       "rule Idle:\n"
                                       "    each: Order.Held\n"
                                       "    group: facts\n"
                                       "    keep Waiting\n"
                                       "rule Armed:\n"
                                       "    each: Ready\n"
                                       "    group: facts\n"
                                       "    keep Primed\n"
                                       "rule Bright:\n"
                                       "    each: Glow as g\n"
                                       "    group: facts\n"
                                       "    where: g.level > 0.5\n"
                                       "    keep Lit\n"}},
                                     "transitions");
    const auto handler = [&](const std::string& name) {
        const auto body = generated_function(code, "void " + name + "_on(entt::registry& registry");
        REQUIRE_FALSE(body.empty());
        return body;
    };
    CHECK_FALSE(handler("apply").contains("KeepTouchOnExit"));
    CHECK_FALSE(handler("mark").contains("KeepTouchOnExit"));
    CHECK_FALSE(handler("shine").contains("KeepTouchOnExit"));
}

TEST_CASE("Codegen EnTT: a user extern rule marks the whole slot of what it writes",
          "[codegen-entt][extern-writes]") {
    const auto code = linked_codegen("user_extern_writes",
                                     {{"user_writes",
                                       "module user_writes\n"
                                       "use std.core\n"
                                       "trait Score:\n"
                                       "    var points: int = 0\n"
                                       "trait Winning\n"
                                       "entity Board:\n"
                                       "    Score\n"
                                       "group facts:\n"
                                       "    phase: tick\n"
                                       "extern rule AddScore:\n"
                                       "    each:\n"
                                       "        Score\n"
                                       "    on tick:\n"
                                       "        reads:\n"
                                       "            Score\n"
                                       "        writes:\n"
                                       "            Score\n"
                                       "rule Win:\n"
                                       "    each:\n"
                                       "        Score as s\n"
                                       "    group: facts\n"
                                       "    where:\n"
                                       "        s.points > 10\n"
                                       "    keep Winning\n"}},
                                     "user_writes");
    CHECK(std::regex_search(code, std::regex(R"(\);\n\s*cactus::runtime::entt_backend::generated_change_feeds\(registry\)\.touch\(\d+U?\);)")));
}

TEST_CASE("Codegen EnTT: every stdlib extern rule that writes has a body that reports its writes",
          "[codegen-entt][stdlib][extern-writes]") {
    const auto dir  = std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "codegen_entt_linked" / "all_stdlib_writes";
    const auto root = cactus_test::write_all_stdlib_program(dir);
    cactus_test::ProgramPipeline pipeline(dir / "build");
    const auto linked = pipeline.link(root);
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    std::size_t writing = 0;
    for (const auto& declaration : linked.program->ast->declarations) {
        const auto* rule = std::get_if<ExternRuleNode>(&declaration);
        if (rule == nullptr || !rule->is_stdlib ||
            std::ranges::none_of(rule->handlers, [](const auto& handler) { return !handler.writes.empty(); })) {
            continue;
        }
        ++writing;
        CAPTURE(rule->name);
        CHECK(EnttSystemEmitter::reports_own_writes(*rule));
    }
    CHECK(writing == 6);
}

TEST_CASE("Codegen EnTT: a field fold starts at its members and reports net changes at the end",
          "[codegen-entt][field-folds]") {
    const auto code = linked_codegen("field_fold_members",
                                     {{"folds",
                                       "module folds\n"
                                       "use std.core\n"
                                       "trait Mark:\n"
                                       "    var color: int = 0\n"
                                       "trait Red\n"
                                       "template Pin:\n"
                                       "    Mark\n"
                                       "    Red\n"
                                       "rule Fill:\n"
                                       "    on load:\n"
                                       "        spawn Pin()\n"
                                       "rule Base:\n"
                                       "    each: Mark as m\n"
                                       "    on tick:\n"
                                       "        m.color = 1\n"
                                       "rule Top:\n"
                                       "    each: Mark as m, Red\n"
                                       "    after: Base\n"
                                       "    on tick:\n"
                                       "        m.color = 2\n"}},
                                     "folds");
    for (const auto& [member, position] : std::vector<std::pair<std::string, std::string>>{{"base_on", "0"}, {"top_on", "1"}}) {
        CAPTURE(member);
        const auto body = generated_function(code, "void " + member + "(entt::registry& registry");
        CHECK(body.contains("::cactus_gen::detail::fold_0_enter(registry, tick);"));
        CHECK(body.contains("::cactus_gen::detail::fold_0_leave(registry, tick, " + position + ");"));
        CHECK(body.contains("cactus_fold.add(*run_start.dirty);"));
        CHECK_FALSE(body.contains("touch_changed_field("));
        CHECK_FALSE(body.contains("assign_changed("));
    }
    const auto leave = generated_function(code, "void fold_0_leave(entt::registry& registry");
    std::smatch touch;
    REQUIRE(std::regex_search(leave, touch, std::regex(R"(touch_changed_field\(feeds, (\d+)U, entity, (\d+)U, "Mark\.color"\))")));
    // Only the fold's own reader follows the fold field.
    const auto reads = std::regex(R"(feeds\.read\()" + touch[1].str() + R"(, (\d+)\);)");
    std::vector<std::string> readers;
    for (auto it = std::sregex_iterator(code.begin(), code.end(), reads); it != std::sregex_iterator(); ++it) {
        readers.push_back((*it)[1].str());
    }
    CHECK(readers == std::vector<std::string>{touch[2].str()});
    const auto enter = generated_function(code, "void fold_0_enter(entt::registry& registry");
    CHECK(enter.contains("::cactus_gen::detail::folds::base_on(registry, phase);"));
    CHECK(enter.contains("::cactus_gen::detail::folds::top_on(registry, phase);"));
    CHECK(enter.contains("state.run.add_outside(feeds.take(" + touch[2].str() + "));"));
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity,bugprone-unchecked-optional-access)

TEST_CASE("Codegen EnTT: asset names are generated only for the reference comparison", "[codegen-entt][reference-dump]") {
    const auto code = linked_codegen("reference_asset_names",
                                     {{"icons",
                                       "module icons\n"
                                       "use std.core\n"
                                       "asset Leaf: texture = \"leaf.png\"\n"
                                       "asset Stone: texture = \"stone.png\"\n"
                                       "trait Badge:\n"
                                       "    var icon: texture_id\n"
                                       "    var size: int = 1\n"
                                       "entity Shield:\n"
                                       "    Badge\n"
                                       "rule Wear:\n"
                                       "    each: Badge as b\n"
                                       "    on tick:\n"
                                       "        b.icon = Stone\n"}},
                                     "icons");
    CHECK(code.contains("asset_names{\"\", \"icons.Leaf\", \"icons.Stone\"};"));
    CHECK(code.contains("sink.assets(\"icon\", component->icon);"));
    CHECK(code.contains("sink.field(\"size\", component->size);"));

    const auto plain = without_blocks(without_linearization_harness(code),
                                      "#ifdef CACTUS_REFERENCE_DIFF\n",
                                      "#else  // CACTUS_REFERENCE_DIFF\n",
                                      "#endif  // CACTUS_REFERENCE_DIFF\n");
    CHECK_FALSE(plain.contains("asset_names{"));
}

TEST_CASE("Codegen EnTT: a host edit changes states and ranged traits as a handler does", "[codegen-entt][host-edit]") {
    const auto code = linked_codegen("host_edit_states",
                                     {{"modes",
                                       "module modes\n"
                                       "use std.core\n"
                                       "state Mode:\n"
                                       "    Idle\n"
                                       "    Busy:\n"
                                       "        var left: int = 3\n"
                                       "trait Rank:\n"
                                       "    let level: int in range(0, 4)\n"
                                       "entity A:\n"
                                       "    Mode.Busy\n"
                                       "    Rank\n"
                                       "entity B:\n"
                                       "    Mode\n"}},
                                     "modes");
    const auto host = generated_function(code, "void reference_diff_host_command(");
    CHECK(host.contains("if (command.trait == \"modes.Mode.Busy\")"));
    CHECK(host.contains("enter_state<"));
    CHECK(host.contains("if (command.trait == \"modes.Mode\")"));
    CHECK(host.contains("queue_host_state_removal<"));
    CHECK(host.contains("check_ranges_rank("));
}

TEST_CASE("Codegen EnTT: host edits are generated only for the reference comparison",
          "[codegen-entt][host-edit]") {
    const auto code = linearization_codegen();
    const auto entry =
        "void reference_diff_host_edit(entt::registry& registry, const EntityRanks& ranks, const "
        "std::vector<HostCommand>& commands)";
    REQUIRE(code.contains(entry));
    const auto speed = generated_function(code, "::Speed& value) {");
    CHECK(speed.contains("if (name == \"value\")"));
    CHECK(code.contains("if (command.trait == \"test.Speed\")"));

    const auto plain = without_blocks(without_linearization_harness(code),
                                      "#ifdef CACTUS_REFERENCE_DIFF\n",
                                      "#else  // CACTUS_REFERENCE_DIFF\n",
                                      "#endif  // CACTUS_REFERENCE_DIFF\n");
    CHECK_FALSE(plain.contains("reference_diff_host_edit"));
    CHECK_FALSE(plain.contains("host_fields"));
    CHECK_FALSE(plain.contains("HostCommand"));
}
