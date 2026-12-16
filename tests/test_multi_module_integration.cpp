// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity,bugprone-unchecked-optional-access)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "common/error_reporter.hpp"
#include "common/template_metadata.hpp"
#include "frontend/lexer.hpp"
#include "frontend/module_artifact.hpp"
#include "frontend/module_resolver.hpp"
#include "frontend/parser.hpp"
#include "frontend/program_linker.hpp"
#include "frontend/semantic_analyzer.hpp"
#include "frontend/symbol_identity.hpp"

#include "backends/cpp-entt/cpp_entt_codegen.hpp"
#include "backends/cpp-entt/type_utils.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

using namespace cactus;
namespace fs = std::filesystem;

static fs::path fixtures_dir() {
    return fs::path(CACTUS_TEST_FIXTURES_DIR) / "multi_module";
}

static fs::path integration_build_dir() {
    return fs::path(CACTUS_TEST_FIXTURES_DIR) / "integration_build";
}

// ── Helper: compile a single .cactus file ──────────────────────────────────

/// Lex, parse and semantically analyze one file with optional imports.
/// Returns (program, decorated) or reports errors.
static std::optional<DecoratedProgram> compile_file(const fs::path& path,
                                                    ErrorReporter& errors,
                                                    const ModuleImports& imports = {}) {
    // Read source
    std::ifstream ifs(path);
    if (!ifs) {
        errors.error({}, "cannot open file: " + path.string());
        return std::nullopt;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    std::string source = ss.str();

    // Lex
    Lexer lexer(source, path.string(), errors);
    auto tokens = lexer.tokenize();
    if (errors.has_errors()) {
        return std::nullopt;
    }

    // Parse
    Parser parser(std::move(tokens), errors);
    auto program_node = parser.parse_program();
    if (errors.has_errors()) {
        return std::nullopt;
    }

    // Semantic analyze
    SemanticAnalyzer analyzer(errors);
    auto decorated = analyzer.analyze(program_node, imports);
    if (errors.has_errors()) {
        return std::nullopt;
    }

    return decorated;
}

// ── Task 7.2: End-to-end integration tests ────────────────────────────────────

TEST_CASE("integration: compile player.cactus and save artifact", "[integration][7.2]") {
    auto build_dir = integration_build_dir() / "player_only";
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    auto decorated = compile_file(fixtures_dir() / "player.cactus", errors);

    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(decorated.has_value());
    CHECK(decorated->traits.count("Position") == 1);
    CHECK(decorated->traits.at("Position").is_pub);

    // Save artifact
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(*decorated, "player", build_dir));
    REQUIRE_FALSE(errors.has_errors());
    CHECK(fs::exists(build_dir / "player.cmod"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("integration: resolve → compile → link player + level", "[integration][7.2]") {
    auto build_dir = integration_build_dir() / "player_level";
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    // Step 1: Compile player.cactus (no dependencies)
    ErrorReporter player_errors;
    auto player_prog = compile_file(fixtures_dir() / "player.cactus", player_errors);
    REQUIRE_FALSE(player_errors.has_errors());
    REQUIRE(player_prog.has_value());

    // Step 2: Save player artifact
    ModuleArtifact artifact(player_errors);
    REQUIRE(artifact.save(*player_prog, "player", build_dir));

    // Step 3: Build imports for level (player is a dependency)
    ImportedSymbols player_syms;
    player_syms.module_name = "player";
    for (auto& [name, trait] : player_prog->traits) {
        if (trait.is_pub) {
            player_syms.traits[name] = trait;
        }
    }
    ModuleImports level_imports;
    level_imports.add("player", std::move(player_syms));

    // Step 4: Compile level.cactus with player imports
    ErrorReporter level_errors;
    auto level_prog = compile_file(fixtures_dir() / "level.cactus", level_errors, level_imports);
    REQUIRE_FALSE(level_errors.has_errors());
    REQUIRE(level_prog.has_value());
    CHECK(level_prog->traits.count("LevelData") == 1);

    // Step 5: Save level artifact
    ModuleArtifact level_artifact(level_errors);
    REQUIRE(level_artifact.save(*level_prog, "level", build_dir));

    // Step 6: Link player.cmod + level.cmod
    ErrorReporter link_errors;
    ProgramLinker linker(link_errors);
    auto merged = linker.link({build_dir / "player.cmod", build_dir / "level.cmod"});

    REQUIRE_FALSE(link_errors.has_errors());
    REQUIRE(merged.has_value());
    CHECK(merged->traits.count("player.Position") == 1);
    CHECK(merged->traits.count("level.LevelData") == 1);
    CHECK(merged->traits.at("player.Position").is_pub);
    CHECK(merged->traits.at("level.LevelData").is_pub);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("integration: module resolver produces topo order for multi_module fixtures", "[integration][7.2]") {
    // ModuleResolver on level.cactus (which depends on player)
    ErrorReporter errors;
    ModuleResolver resolver(errors);
    auto modules = resolver.resolve(fixtures_dir() / "level.cactus");

    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(modules.size() >= 2);  // at least player + level

    // player must come before level in topo order (dependencies first)
    size_t player_idx = SIZE_MAX;
    size_t level_idx  = SIZE_MAX;
    for (size_t i = 0; i < modules.size(); ++i) {
        if (modules[i].qualified_name == "player") {
            player_idx = i;
        }
        if (modules[i].qualified_name == "level") {
            level_idx = i;
        }
    }
    REQUIRE(player_idx != SIZE_MAX);
    REQUIRE(level_idx != SIZE_MAX);
    CHECK(player_idx < level_idx);
}

TEST_CASE("integration: full pipeline using module resolver", "[integration][7.2]") {
    auto build_dir = integration_build_dir() / "full_pipeline";
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    // Resolve from level.cactus (which uses player)
    ErrorReporter resolve_errors;
    ModuleResolver resolver(resolve_errors);
    auto modules = resolver.resolve(fixtures_dir() / "level.cactus");
    REQUIRE_FALSE(resolve_errors.has_errors());
    REQUIRE_FALSE(modules.empty());

    // Compile modules in topo order (leaves first)
    std::unordered_map<std::string, DecoratedProgram> compiled;
    std::vector<fs::path> artifact_paths;

    for (auto& mod : modules) {
        // Build imports from already-compiled dependencies
        ModuleImports imports;
        for (auto& dep_name : mod.dependencies) {
            auto it = compiled.find(dep_name);
            if (it != compiled.end()) {
                ImportedSymbols syms;
                syms.module_name = dep_name;
                for (auto& [name, trait] : it->second.traits) {
                    if (trait.is_pub) {
                        syms.traits[name] = trait;
                    }
                }
                for (auto& [name, strct] : it->second.structs) {
                    syms.structs[name] = strct;
                }
                for (auto& [name, enm] : it->second.enums) {
                    syms.enums[name] = enm;
                }
                imports.add(dep_name, std::move(syms));
            }
        }

        ErrorReporter mod_errors;
        auto prog = compile_file(mod.file_path, mod_errors, imports);
        REQUIRE_FALSE(mod_errors.has_errors());
        REQUIRE(prog.has_value());

        // Save artifact
        ModuleArtifact artifact(mod_errors);
        REQUIRE(artifact.save(*prog, mod.qualified_name, build_dir));
        artifact_paths.push_back(build_dir / (mod.qualified_name + ".cmod"));

        compiled[mod.qualified_name] = std::move(*prog);
    }

    // Link all artifacts
    ErrorReporter link_errors;
    ProgramLinker linker(link_errors);
    auto merged = linker.link(artifact_paths);

    REQUIRE_FALSE(link_errors.has_errors());
    REQUIRE(merged.has_value());

    // Both traits should be in the merged program
    CHECK(merged->traits.count("player.Position") == 1);
    CHECK(merged->traits.count("level.LevelData") == 1);

    fs::remove_all(build_dir, ec);
}

// ── std.editor cross-module test (add-std-editor, task 5.4) ────────────────

TEST_CASE("integration: game_templates + editor_module cross-compile with std.editor", "[integration][editor]") {
    auto build_dir = integration_build_dir() / "editor_cross";
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    // Step 1: Compile game_templates.cactus (defines templates and Renderable trait)
    ErrorReporter gt_errors;
    auto gt_prog = compile_file(fixtures_dir() / "game_templates.cactus", gt_errors);
    REQUIRE_FALSE(gt_errors.has_errors());
    REQUIRE(gt_prog.has_value());
    CHECK(gt_prog->traits.count("Renderable") == 1);
    CHECK(gt_prog->pub_templates.count("Box") == 1);
    CHECK(gt_prog->pub_templates.count("PlayerSpawn") == 1);

    // Step 2: Save game_templates artifact
    ModuleArtifact gt_artifact(gt_errors);
    REQUIRE(gt_artifact.save(*gt_prog, "game_templates", build_dir));

    // Step 3: Build imports for editor_module
    ImportedSymbols gt_syms;
    gt_syms.module_name = "game_templates";
    for (auto& [name, trait] : gt_prog->traits) {
        if (trait.is_pub) {
            gt_syms.traits[name] = trait;
        }
    }
    for (const auto& name : gt_prog->pub_templates) {
        gt_syms.templates[name] = exported_template(*gt_prog, "game_templates", name);
    }
    ModuleImports editor_imports;
    editor_imports.add("game_templates", std::move(gt_syms));

    // Step 4: Compile editor_module.cactus importing game_templates + std.editor
    ErrorReporter editor_errors;
    auto editor_prog = compile_file(fixtures_dir() / "editor_module.cactus", editor_errors, editor_imports);
    REQUIRE_FALSE(editor_errors.has_errors());
    REQUIRE(editor_prog.has_value());

    // editor_module has locally declared traits (EditorLocked, EditorState) and uses imported Renderable via
    // filter/entity
    CHECK(editor_prog->traits.count("EditorLocked") == 1);
    CHECK(editor_prog->traits.count("EditorState") == 1);

    // Save and link
    ModuleArtifact editor_artifact(editor_errors);
    REQUIRE(editor_artifact.save(*editor_prog, "editor_module", build_dir));

    ErrorReporter link_errors;
    ProgramLinker linker(link_errors);
    auto merged = linker.link({build_dir / "game_templates.cmod", build_dir / "editor_module.cmod"});

    REQUIRE_FALSE(link_errors.has_errors());
    REQUIRE(merged.has_value());
    // Merged program should have Renderable (from game_templates) and local traits (from editor_module)
    CHECK(merged->traits.count("game_templates.Renderable") == 1);
    CHECK(merged->traits.count("editor_module.EditorLocked") == 1);
    CHECK(merged->traits.count("editor_module.EditorState") == 1);

    fs::remove_all(build_dir, ec);
}

// ── Editor input ordering (add-editor-camera-navigation, task 1.6) ─────────

/// Lex, parse and semantically analyze source text, keeping the parsed AST
/// alive in program_out for merged-AST code generation.
static std::optional<DecoratedProgram> compile_source(const std::string& source,
                                                      const std::string& filename,
                                                      ProgramNode& program_out,
                                                      ErrorReporter& errors,
                                                      const ModuleImports& imports = {}) {
    Lexer lexer(source, filename, errors);
    auto tokens = lexer.tokenize();
    if (errors.has_errors()) {
        return std::nullopt;
    }
    Parser parser(std::move(tokens), errors);
    program_out = parser.parse_program();
    if (errors.has_errors()) {
        return std::nullopt;
    }
    SemanticAnalyzer analyzer(errors);
    auto decorated = analyzer.analyze(program_out, imports);
    if (errors.has_errors()) {
        return std::nullopt;
    }
    return decorated;
}

TEST_CASE("integration: imported input phase handlers preserve linked declaration order",
          "[integration][phase][input]") {
    auto build_dir = integration_build_dir() / "input_order";
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    // Step 1: Compile a dependency that owns the frame root and input phase.
    const std::string lib_source =
        "module editorlib\n"
        "\n"
        "pub extern event frame:\n"
        "    dt: float\n"
        "pub phase input:\n"
        "    from:\n"
        "        frame\n"
        "pub trait EditorNavState:\n"
        "    var moves: float\n"
        "entity Navigator:\n"
        "    EditorNavState\n"
        "rule EditorNav:\n"
        "    each:\n"
        "        EditorNavState\n"
        "    on input:\n"
        "        moves = moves + 1.0\n";
    ErrorReporter lib_errors;
    ProgramNode lib_ast;
    auto lib_prog = compile_source(lib_source, "editorlib.cactus", lib_ast, lib_errors);
    REQUIRE_FALSE(lib_errors.has_errors());
    REQUIRE(lib_prog.has_value());

    ModuleArtifact lib_artifact(lib_errors);
    REQUIRE(lib_artifact.save(*lib_prog, "editorlib", build_dir));

    // Step 2: Compile a root module with its own `on input` gameplay rule.
    ImportedSymbols lib_syms;
    lib_syms.module_name = "editorlib";
    for (auto& [name, trait] : lib_prog->traits) {
        if (trait.is_pub) {
            lib_syms.traits[name] = trait;
        }
    }
    const auto input_symbol         = make_symbol_id(SymbolKind::Phase, "editorlib", "input");
    const auto& input_phase         = lib_prog->phases.at("input");
    lib_syms.phase_symbols["input"] = ImportedPhase{.name            = input_symbol.local_name,
                                                    .module_name     = input_symbol.module.name,
                                                    .canonical_id    = make_canonical_id(input_symbol),
                                                    .symbol_id       = input_symbol,
                                                    .fields          = input_phase.fields,
                                                    .upstream_phases = input_phase.upstream_phases,
                                                    .runtime_root    = input_phase.runtime_root,
                                                    .every_seconds   = input_phase.every_seconds,
                                                    .max_repetitions = input_phase.max_repetitions};
    ModuleImports root_imports;
    root_imports.add("editorlib", std::move(lib_syms));

    const std::string root_source =
        "module root\n"
        "use editorlib\n"
        "\n"
        "trait PlayerState:\n"
        "    var moves: float\n"
        "entity Player:\n"
        "    PlayerState\n"
        "rule GameplayInput:\n"
        "    each:\n"
        "        PlayerState\n"
        "    on editorlib.input:\n"
        "        moves = moves + 1.0\n";
    ErrorReporter root_errors;
    ProgramNode root_ast;
    auto root_prog = compile_source(root_source, "root.cactus", root_ast, root_errors, root_imports);
    REQUIRE_FALSE(root_errors.has_errors());
    REQUIRE(root_prog.has_value());

    ModuleArtifact root_artifact(root_errors);
    REQUIRE(root_artifact.save(*root_prog, "root", build_dir));

    // Step 3: Link artifacts and rebuild the merged codegen AST the way
    // src/main.cpp does — imported module declarations precede root-module
    // declarations (topological merge order, dependencies first).
    ErrorReporter link_errors;
    ProgramLinker linker(link_errors);
    auto merged = linker.link({build_dir / "editorlib.cmod", build_dir / "root.cmod"});
    REQUIRE_FALSE(link_errors.has_errors());
    REQUIRE(merged.has_value());

    ProgramNode merged_ast;
    merged_ast.declarations.insert(merged_ast.declarations.end(),
                                   std::make_move_iterator(lib_ast.declarations.begin()),
                                   std::make_move_iterator(lib_ast.declarations.end()));
    merged_ast.declarations.insert(merged_ast.declarations.end(),
                                   std::make_move_iterator(root_ast.declarations.begin()),
                                   std::make_move_iterator(root_ast.declarations.end()));
    merged->ast = &merged_ast;

    const auto code = CppEnttCodegen::generate(*merged);

    // Step 4: Graph dispatch uses the canonical phase identity and stable linked
    // declaration order: dependency handler first, root handler second.
    const auto dispatch_start =
        code.find("void generated_dispatch_phase(entt::registry& registry, const ::cactus_gen::editorlib::InputPhase& phase) {");
    REQUIRE(dispatch_start != std::string::npos);
    const auto dispatch_end = code.find("\n}\n", dispatch_start);
    REQUIRE(dispatch_end != std::string::npos);
    const auto dispatch     = code.substr(dispatch_start, dispatch_end - dispatch_start);
    const auto editor_pos   = dispatch.find("editor_nav_on(registry, phase);");
    const auto gameplay_pos = dispatch.find("gameplay_input_on(registry, phase);");
    REQUIRE(editor_pos != std::string::npos);
    REQUIRE(gameplay_pos != std::string::npos);
    CHECK(editor_pos < gameplay_pos);

    fs::remove_all(build_dir, ec);
}

// ── Editor glue emission under canonical trait keys ─────────────────────────
// (fix-editor-glue-canonical-traits, D5) Programs linked from artifacts key
// DecoratedProgram.traits by canonical id; editor glue emission must survive
// that keying. Hand-built simple-name-keyed programs would pass regardless.

static fs::path stdlib_dir() {
    return fs::path(CACTUS_TEST_FIXTURES_DIR).parent_path().parent_path() / "stdlib";
}

TEST_CASE("integration: std.core declares canonical external frame and phase graph",
          "[integration][stdlib][phase][7.1]") {
    const std::vector<fs::path> search_paths{stdlib_dir()};
    const auto core_path = ModuleResolver::locate_file("std.core", search_paths);
    REQUIRE_FALSE(core_path.empty());

    ErrorReporter errors;
    const auto core = compile_file(core_path, errors);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(core.has_value());

    REQUIRE(core->events.contains("frame"));
    const auto& frame = core->events.at("frame");
    CHECK(frame.is_pub);
    CHECK(frame.is_external);
    REQUIRE(frame.symbol_id.has_value());
    CHECK(*frame.symbol_id == make_symbol_id(SymbolKind::Event, "std.core", "frame"));
    CHECK_FALSE(core->events.contains("input"));
    CHECK_FALSE(core->events.contains("fixed_tick"));
    CHECK_FALSE(core->events.contains("tick"));
    CHECK_FALSE(core->events.contains("late_tick"));

    for (const auto* phase_name : {"input", "fixed_tick", "tick", "late_tick", "render"}) {
        REQUIRE(core->phases.contains(phase_name));
        CHECK(core->phases.at(phase_name).is_pub);
    }
    const auto frame_id = make_symbol_id(SymbolKind::Event, "std.core", "frame");
    REQUIRE(core->phases.at("input").runtime_root.has_value());
    CHECK(*core->phases.at("input").runtime_root == frame_id);
    REQUIRE(core->phases.at("fixed_tick").every_seconds.has_value());
    CHECK(*core->phases.at("fixed_tick").every_seconds > 0.016);
    CHECK(*core->phases.at("fixed_tick").every_seconds < 0.017);
    CHECK(core->phases.at("fixed_tick").max_repetitions == 8);
    REQUIRE(core->phases.at("render").after_phases.size() == 1);
    CHECK(core->phases.at("render").after_phases.front().symbol ==
          make_symbol_id(SymbolKind::Phase, "std.core", "late_tick"));
    CHECK(core->execution_graph.phases.size() == 5);
}

TEST_CASE("integration: std.core exports KeepOnLoad, not Persistent", "[integration][stdlib][scene-loading]") {
    const std::vector<fs::path> search_paths{stdlib_dir()};
    const auto core_path = ModuleResolver::locate_file("std.core", search_paths);
    REQUIRE_FALSE(core_path.empty());

    ErrorReporter errors;
    const auto core = compile_file(core_path, errors);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(core.has_value());
    REQUIRE(core->traits.contains("KeepOnLoad"));
    CHECK(core->traits.at("KeepOnLoad").is_pub);
    CHECK_FALSE(core->traits.contains("Persistent"));

    ModuleImports imports;
    imports.add("std.core", ModuleArtifact::extract_pub_symbols("std.core", *core), {}, core->non_pub_templates);
    const auto entity_with = [&imports](const std::string& trait, ErrorReporter& app_errors) {
        ProgramNode app;
        return compile_source("module app\n"
                              "use std.core\n"
                              "pub entity Keeper:\n"
                              "    " +
                                  trait + "\n",
                              "app.cactus",
                              app,
                              app_errors,
                              imports);
    };
    ErrorReporter keep_errors;
    CHECK(entity_with("KeepOnLoad", keep_errors).has_value());
    ErrorReporter old_errors;
    CHECK_FALSE(entity_with("Persistent", old_errors).has_value());
}

/// Mirrors src/main.cpp's multi-module pipeline: resolve against the real
/// stdlib, compile+save each module in topo order, link the artifacts, and
/// attach the merged codegen AST plus root module name.
static std::optional<DecoratedProgram> link_with_stdlib(const std::string& root_source,
                                                        const std::string& root_module,
                                                        const fs::path& build_dir,
                                                        ProgramNode& merged_ast_out,
                                                        const std::optional<fs::path>& module_dir = std::nullopt,
                                                        std::vector<std::string>* link_diagnostics = nullptr) {
    fs::create_directories(build_dir);
    const auto root_file = build_dir / (root_module + ".cactus");
    {
        std::ofstream ofs(root_file);
        ofs << root_source;
    }
    std::vector<fs::path> search_paths{stdlib_dir()};
    if (module_dir.has_value()) {
        search_paths.push_back(*module_dir);
    }

    ErrorReporter resolve_errors;
    ModuleResolver resolver(resolve_errors);
    auto modules = resolver.resolve(root_file, search_paths);
    REQUIRE_FALSE(resolve_errors.has_errors());
    REQUIRE_FALSE(modules.empty());

    std::unordered_map<std::string, DecoratedProgram> compiled;
    std::vector<fs::path> artifact_paths;
    std::vector<std::unique_ptr<ProgramNode>> module_asts;

    // std.core runtime declarations are implicitly in scope for every module.
    {
        const auto std_core_path = ModuleResolver::locate_file("std.core", search_paths);
        REQUIRE_FALSE(std_core_path.empty());
        ErrorReporter core_errors;
        auto core_prog = compile_file(std_core_path, core_errors);
        REQUIRE_FALSE(core_errors.has_errors());
        REQUIRE(core_prog.has_value());
        ModuleArtifact core_artifact(core_errors);
        REQUIRE(core_artifact.save(*core_prog, "std.core", build_dir));
        artifact_paths.push_back(build_dir / "std.core.cmod");
        compiled["std.core"] = std::move(*core_prog);
    }

    for (const auto& mod : modules) {
        if (compiled.contains(mod.qualified_name)) {
            continue;
        }
        std::ifstream ifs(mod.file_path);
        REQUIRE(ifs.good());
        std::ostringstream src;
        src << ifs.rdbuf();

        ErrorReporter mod_errors;
        auto ast = std::make_unique<ProgramNode>();
        Lexer lexer(src.str(), mod.file_path.string(), mod_errors);
        auto tokens = lexer.tokenize();
        REQUIRE_FALSE(mod_errors.has_errors());
        Parser parser(std::move(tokens), mod_errors);
        *ast = parser.parse_program();
        REQUIRE_FALSE(mod_errors.has_errors());

        ModuleImports imports;
        if (mod.qualified_name != "std.core") {
            imports.add("std.core",
                        ModuleArtifact::extract_pub_symbols("std.core", compiled.at("std.core")),
                        {},
                        compiled.at("std.core").non_pub_templates);
        }
        for (const auto& dep_name : mod.dependencies) {
            auto it = compiled.find(dep_name);
            if (it == compiled.end()) {
                continue;
            }
            std::vector<std::string> qualifiers;
            for (const auto& decl : ast->declarations) {
                const auto* use = std::get_if<UseNode>(&decl);
                if (use != nullptr && use->module_name == dep_name) {
                    qualifiers.push_back(use->alias.value_or(use->module_name));
                }
            }
            if (qualifiers.empty()) {
                qualifiers.push_back(dep_name);
            }
            for (const auto& qualifier : qualifiers) {
                imports.add(qualifier,
                            ModuleArtifact::extract_pub_symbols(dep_name, it->second),
                            {},
                            it->second.non_pub_templates);
            }
        }

        SemanticAnalyzer analyzer(mod_errors);
        auto dec = analyzer.analyze(*ast, imports);
        if (mod_errors.has_errors()) {
            for (const auto& diag : mod_errors.diagnostics()) {
                UNSCOPED_INFO(mod.qualified_name << ": " << diag.message);
            }
        }
        REQUIRE_FALSE(mod_errors.has_errors());

        ModuleArtifact artifact(mod_errors);
        REQUIRE(artifact.save(dec, mod.qualified_name, build_dir));
        artifact_paths.push_back(build_dir / (mod.qualified_name + ".cmod"));

        merged_ast_out.declarations.insert(merged_ast_out.declarations.end(),
                                           std::make_move_iterator(ast->declarations.begin()),
                                           std::make_move_iterator(ast->declarations.end()));
        module_asts.push_back(std::move(ast));
        compiled[mod.qualified_name] = std::move(dec);
    }

    ErrorReporter link_errors;
    ProgramLinker linker(link_errors);
    auto merged = linker.link(artifact_paths, &merged_ast_out);
    if (link_diagnostics != nullptr) {
        for (const auto& diag : link_errors.diagnostics()) {
            link_diagnostics->push_back(diag.message);
        }
        if (!merged.has_value()) {
            return std::nullopt;
        }
    }
    for (const auto& diag : link_errors.diagnostics()) {
        UNSCOPED_INFO(diag.message);
    }
    REQUIRE_FALSE(link_errors.has_errors());
    REQUIRE(merged.has_value());
    merged->ast         = &merged_ast_out;
    merged->module_name = root_module;
    return merged;
}

namespace {

const std::string kHiddenLibrary =
    "module vis\n"
    "pub trait Thing\n"
    "pub trait Port\n"
    "pub relation Hidden:\n"
    "    from: Thing\n"
    "    to: Port\n";

std::string hidden_keeper(const std::string& module, const std::string& rule) {
    return "module " + module +
           "\n"
           "use std.core as core\n"
           "use vis\n"
           "pub group hiding:\n"
           "    phase: core.tick\n"
           "rule " +
           rule +
           ":\n"
           "    pairs:\n"
           "        a: vis.Thing\n"
           "        b: vis.Port\n"
           "    group: hiding\n"
           "    keep vis.Hidden(a, b)\n";
}

const std::string kHiddenAdder =
    "module adder\n"
    "use std.core as core\n"
    "use vis\n"
    "rule Hide:\n"
    "    pairs:\n"
    "        a: vis.Thing\n"
    "        b: vis.Port\n"
    "    on core.tick:\n"
    "        add vis.Hidden(a, b)\n";

const std::string kHiddenEntities =
    "entity One:\n"
    "    vis.Thing\n"
    "entity View:\n"
    "    vis.Port\n";

// Removes a test's module directory when the test ends.
struct ModuleDirGuard {
    fs::path dir;
    explicit ModuleDirGuard(fs::path path)
        : dir(std::move(path)) {}
    ModuleDirGuard(const ModuleDirGuard&)            = delete;
    ModuleDirGuard& operator=(const ModuleDirGuard&) = delete;
    ModuleDirGuard(ModuleDirGuard&&)                 = delete;
    ModuleDirGuard& operator=(ModuleDirGuard&&)      = delete;
    ~ModuleDirGuard() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

fs::path write_modules(const std::string& name, const std::vector<std::pair<std::string, std::string>>& modules) {
    const auto dir = integration_build_dir() / name / "modules";
    std::error_code ec;
    fs::remove_all(dir.parent_path(), ec);
    fs::create_directories(dir);
    for (const auto& [module, source] : modules) {
        std::ofstream(dir / (module + ".cactus")) << source;
    }
    return dir;
}

}  // namespace

TEST_CASE("integration: std.render.meshes lights carry brightness in color, with no intensity field",
          "[integration][stdlib][unbound-color-channels]") {
    ProgramNode ast;
    const auto merged = link_with_stdlib(
        "module game\n"
        "use std.render.meshes as meshes\n"
        "entity Sun:\n"
        "    meshes.DirectionalLight:\n"
        "        color = #FFE0C0FF * 1.5\n"
        "entity Bulb:\n"
        "    meshes.PointLight:\n"
        "        color = #FFFFFFFF * 2.0\n",
        "game",
        integration_build_dir() / "light_color" / "build",
        ast);
    REQUIRE(merged.has_value());
    for (const auto* name : {"std.render.meshes.PointLight", "std.render.meshes.DirectionalLight"}) {
        INFO(name);
        REQUIRE(merged->traits.contains(name));
        const auto& fields = merged->traits.at(name).fields;
        CHECK(std::ranges::find(fields, std::string("color"), &ResolvedField::name) != fields.end());
        CHECK(std::ranges::find(fields, std::string("intensity"), &ResolvedField::name) == fields.end());
    }
}

TEST_CASE("integration: std.input binds the Insert, Delete, Home and End keys", "[integration][stdlib][input]") {
    ProgramNode ast;
    const auto merged = link_with_stdlib(
        "module game\n"
        "use std.input as inp\n"
        "input Place: button\n"
        "    key = inp.Key.Insert\n"
        "input TurnLeft: button\n"
        "    key = inp.Key.Delete\n"
        "input ZoomIn: button\n"
        "    key = inp.Key.Home\n"
        "input ZoomOut: button\n"
        "    key = inp.Key.End\n"
        "trait Probe:\n"
        "    var turns: int = 0\n"
        "entity Thing:\n"
        "    Probe\n"
        "rule Turn:\n"
        "    each: Probe as probe\n"
        "    on input:\n"
        "        if input.pressed(TurnLeft) or input.down(ZoomIn) or input.down(ZoomOut) or input.down(Place):\n"
        "            probe.turns += 1\n",
        "game",
        integration_build_dir() / "navigation_keys" / "build",
        ast);
    REQUIRE(merged.has_value());
    const auto code = CppEnttCodegen::generate(*merged);
    for (const auto* key : {"KEY_INSERT", "KEY_DELETE", "KEY_HOME", "KEY_END"}) {
        INFO(key);
        CHECK(code.contains(key));
    }
}

TEST_CASE("integration: std.color helpers lower to the same float formula in a fragment stage",
          "[integration][stdlib][stdlib-color]") {
    ProgramNode ast;
    const auto merged = link_with_stdlib(
        "module game\n"
        "use std.core\n"
        "use std.color as color\n"
        "trait Spot:\n"
        "    var position: vec2\n"
        "entity Dot:\n"
        "    Spot\n"
        "rule Glow:\n"
        "    each:\n"
        "        Spot as spot\n"
        "    on render.vertex as v:\n"
        "        v.screen_position = spot.position + v.corner\n"
        "    on render.fragment as f:\n"
        "        f.frag_color = color.with_alpha(color.mix(f.tint, color.CLEAR, f.uv.x * 2.0), 1.5)\n",
        "game",
        integration_build_dir() / "color_helpers_glsl" / "build",
        ast);
    REQUIRE(merged.has_value());
    const auto code = CppEnttCodegen::generate(*merged);
    INFO(code.substr(code.find("frag_color"), 2000));
    // Only the outputs' alphas clamp, before the blend; the helpers and the color channels never do.
    CHECK_FALSE(code.contains("clamp(let_"));
    CHECK_FALSE(code.contains("clamp(frag_color.rgb"));
    CHECK(code.contains("return (let_a + ((let_b - let_a) * let_t));"));
    CHECK(code.contains("return vec4(let_base.r, let_base.g, let_base.b, (let_base.a * let_alpha));"));
    CHECK(code.contains(
        "frag_color = std_color_with_alpha(std_color_mix(tint, vec4(0, 0, 0, 0), (uv.x * 2.0)), 1.5);"));
}

TEST_CASE("integration: a module keeps a relation declared in an imported module", "[integration][relations]") {
    const auto modules = write_modules("imported_keep", {{"vis", kHiddenLibrary}});
    const ModuleDirGuard guard(modules.parent_path());
    ProgramNode ast;
    auto merged        = link_with_stdlib(
        hidden_keeper("game", "HideAll") + kHiddenEntities, "game", modules.parent_path() / "build", ast, modules);
    REQUIRE(merged.has_value());
    REQUIRE(merged->relations.contains("vis.Hidden"));
    CHECK(merged->relations.at("vis.Hidden").kept_by == "HideAll");
}

TEST_CASE("integration: an imported relation has one keeper and no other writers", "[integration][relations]") {
    SECTION("two modules keep it") {
        const auto modules = write_modules(
            "imported_keep_twice",
            {{"vis", kHiddenLibrary}, {"first", hidden_keeper("first", "HideA")}, {"second", hidden_keeper("second", "HideB")}});
        const ModuleDirGuard guard(modules.parent_path());
        ProgramNode ast;
        std::vector<std::string> diagnostics;
        const auto merged = link_with_stdlib("module game\nuse first\nuse second\nuse vis\n" + kHiddenEntities,
                                             "game",
                                             modules.parent_path() / "build",
                                             ast,
                                             modules,
                                             &diagnostics);
        CHECK_FALSE(merged.has_value());
        CHECK(std::ranges::any_of(diagnostics, [](const std::string& message) {
            return message == "'vis.Hidden' is kept by both 'first.HideA' and 'second.HideB'";
        }));
    }
    SECTION("another module adds rows") {
        const auto modules =
            write_modules("imported_keep_added",
                          {{"vis", kHiddenLibrary}, {"keeper", hidden_keeper("keeper", "HideAll")}, {"adder", kHiddenAdder}});
        const ModuleDirGuard guard(modules.parent_path());
        ProgramNode ast;
        std::vector<std::string> diagnostics;
        const auto merged = link_with_stdlib("module game\nuse keeper\nuse adder\nuse vis\n" + kHiddenEntities,
                                             "game",
                                             modules.parent_path() / "build",
                                             ast,
                                             modules,
                                             &diagnostics);
        CHECK_FALSE(merged.has_value());
        for (const auto& message : diagnostics) {
            UNSCOPED_INFO(message);
        }
        CHECK(std::ranges::any_of(diagnostics, [](const std::string& message) {
            return message == "'Hidden' is kept by rule 'keeper.HideAll'; rule 'Hide' can't change it";
        }));
    }
}

TEST_CASE("integration: linked 2D editor program emits hit-test/spawn glue and 2D rig",
          "[integration][editor][canonical]") {
    auto build_dir = integration_build_dir() / "editor_glue_2d";
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const std::string source =
        "module editor2d_app\n"
        "use std.transform.flat as tf\n"
        "use std.physics.flat as phys\n"
        "use std.camera.flat as cam2d\n"
        "use std.camera.viewport as vp\n"
        "use std.editor as editor\n"
        "\n"
        "pub template Crate:\n"
        "    tf.WorldTransform\n"
        "    phys.BoxCollider:\n"
        "        size = vec2(1.0, 1.0)\n"
        "\n"
        "pub entity Cam:\n"
        "    cam2d.Camera:\n"
        "        zoom = 32.0\n"
        "    vp.Viewport\n"
        "\n"
        "pub entity Crate1:\n"
        "    tf.WorldTransform\n"
        "    phys.BoxCollider:\n"
        "        size = vec2(1.0, 1.0)\n";

    ProgramNode merged_ast;
    auto merged = link_with_stdlib(source, "editor2d_app", build_dir, merged_ast);
    REQUIRE(merged.has_value());
    // Linked programs key traits canonically — the shape this change fixes.
    REQUIRE(merged->traits.contains("std.transform.flat.WorldTransform"));
    REQUIRE(merged->traits.contains("std.transform.volume.WorldTransform"));

    const auto code = CppEnttCodegen::generate(*merged);

    // Hit-test and spawn impls are registered with resolved component names.
    CHECK(code.find("register_editor_hit_test_impl") != std::string::npos);
    CHECK(code.find("register_editor_spawn_impl") != std::string::npos);
    CHECK(code.find("reg.view<::cactus_gen::stdlib::transform::flat::WorldTransform, "
                    "::cactus_gen::stdlib::physics::flat::BoxCollider>") != std::string::npos);
    CHECK(code.find("wt->position = pos2d") != std::string::npos);

    // 2D rig branch and viewport camera helper.
    CHECK(code.find("EditorCamera2D{.view_center") != std::string::npos);
    CHECK(code.find("set_active_camera_2d") != std::string::npos);

    // Edit-mode HUD overlay gated on the resolved EditorState component.
    CHECK(code.find("registry.view<::cactus_gen::stdlib::editor::EditorState>()") != std::string::npos);
    CHECK(code.find("EDIT [") != std::string::npos);

    // No 3D glue for a flat-only root program.
    CHECK(code.find("register_editor_raycast_impl") == std::string::npos);
    CHECK(code.find("set_active_camera_3d") == std::string::npos);

    // Dimensionality is deterministic across runs.
    CHECK(code == CppEnttCodegen::generate(*merged));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("integration: the editor's spawn refuses a second carrier of a single trait",
          "[integration][editor][single-traits]") {
    auto build_dir = integration_build_dir() / "editor_single_trait";
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const std::string source =
        "module editor_single\n"
        "use std.transform.flat as tf\n"
        "use std.editor as editor\n"
        "\n"
        "single trait Board\n"
        "\n"
        "pub template Plain:\n"
        "    tf.WorldTransform\n"
        "\n"
        "pub template Boarded:\n"
        "    tf.WorldTransform\n"
        "    Board\n";

    ProgramNode merged_ast;
    auto merged = link_with_stdlib(source, "editor_single", build_dir, merged_ast);
    REQUIRE(merged.has_value());

    const auto code = CppEnttCodegen::generate(*merged);

    CHECK(code.contains("if (index == 1 && !cactus::runtime::entt_backend::admits_single_now<"
                        "::cactus_gen::editor_single::Board>(reg, entt::entity{entt::null}, \"Board\")) "
                        "{ return entt::entity{entt::null}; }"));
    CHECK(!code.contains("if (index == 0 &&"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("integration: commit rounds skip a single trait no command can give",
          "[integration][single-traits][commit-round]") {
    auto build_dir = integration_build_dir() / "untracked_single_round";
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const std::string source =
        "module untracked_single\n"
        "use std.core\n"
        "\n"
        "trait Mover:\n"
        "    var x: float = 0.0\n"
        "\n"
        "template Body():\n"
        "    Mover\n"
        "\n"
        "entity Seed:\n"
        "    Mover\n"
        "\n"
        "rule Churn:\n"
        "    each: Mover\n"
        "    on tick:\n"
        "        destroy\n"
        "        spawn Body()\n";

    ProgramNode merged_ast;
    auto merged = link_with_stdlib(source, "untracked_single", build_dir, merged_ast);
    REQUIRE(merged.has_value());
    REQUIRE(merged->traits.contains("std.core.Pace"));

    const auto code = CppEnttCodegen::generate(*merged);

    CHECK(!code.contains("track_single_round<"));
    CHECK(!std::regex_search(code, std::regex(R"(\}, cactus_gen_target_\w+\);)")));

    const auto* pace = EnttCodegenUtils::find_trait(*merged, "Pace");
    REQUIRE(pace != nullptr);
    CHECK(EnttCodegenUtils::round_single_traits(*merged).empty());
    CHECK_THROWS_AS(EnttCodegenUtils::require_round_tracked(*merged, {pace}), std::logic_error);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("integration: commit rounds track only the single trait a spawn gives",
          "[integration][single-traits][commit-round]") {
    auto build_dir = integration_build_dir() / "tracked_single_round";
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const std::string source =
        "module tracked_single\n"
        "use std.core\n"
        "\n"
        "single trait Terrain\n"
        "\n"
        "template Ground():\n"
        "    Terrain\n"
        "\n"
        "entity Land:\n"
        "    Terrain\n"
        "\n"
        "rule Replace:\n"
        "    each: Terrain\n"
        "    on tick:\n"
        "        destroy\n"
        "        spawn Ground()\n";

    ProgramNode merged_ast;
    auto merged = link_with_stdlib(source, "tracked_single", build_dir, merged_ast);
    REQUIRE(merged.has_value());

    const auto code = CppEnttCodegen::generate(*merged);

    CHECK(code.contains("track_single_round<::cactus_gen::tracked_single::Terrain>"));
    CHECK(!code.contains("track_single_round<::cactus_gen::stdlib::core::Pace>"));
    CHECK(std::regex_search(code, std::regex(R"(\}, cactus_gen_target_\w+\);)")));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("integration: a handler on a dotted cross-module event trigger resolves self and reads event fields",
          "[integration][pointer][handler-event]") {
    // Regression test for a real bug found while writing add-standard-ui's
    // section 11 example: handler_event resolution (self-reference and event
    // field access validity) looked event structs up by handler.event_name
    // verbatim, which is the *dotted* source spelling ("pointer.Click") for a
    // cross-module trigger — event_structs_ is keyed by simple event names,
    // so the lookup always missed and both `self` and `<alias>.<field>`
    // silently failed with "only allowed inside rule event handlers", for
    // every dotted `on <module>.<Event>:` handler in the language (i.e. std.pointer's
    // entire targeted-event surface, unless the consumer imports the event
    // unqualified). Fixed by resolving via handler.resolved_trigger's already-
    // resolved symbol instead of the raw source string.
    auto build_dir = integration_build_dir() / "dotted_event_handler_self";
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const std::string source =
        "module dotted_event_app\n"
        "use std.pointer as pointer\n"
        "use std.ui as ui\n"
        "\n"
        "trait ClickCounter:\n"
        "    var count: int = 0\n"
        "    var last_x: float = 0.0\n"
        "\n"
        "rule HandleButtonClick:\n"
        "    each:\n"
        "        ClickCounter as counter\n"
        "        pointer.PointerTarget\n"
        "\n"
        "    on pointer.Click as click:\n"
        "        counter.count = counter.count + 1\n"
        "        counter.last_x = click.position.x\n"
        "        emit pointer.PointerPress to self\n"
        "\n"
        "pub entity Button1:\n"
        "    ClickCounter\n"
        "    pointer.PointerTarget\n";

    ProgramNode merged_ast;
    auto merged = link_with_stdlib(source, "dotted_event_app", build_dir, merged_ast);
    REQUIRE(merged.has_value());

    const auto code = CppEnttCodegen::generate(*merged);

    // `self` in the targeted emit resolved and lowered instead of erroring
    // ("self only allowed inside rule event handlers"): the emission call and
    // the targeted event's generated type both appear. Generated event types
    // are namespaced by the consuming module (dotted_event_app), not the
    // declaring module (std.pointer).
    CHECK(code.find("generated_emit_targeted_event(") != std::string::npos);
    CHECK(code.find("::cactus_gen::dotted_event_app::PointerPressEvent") != std::string::npos);
    // The aliased event occurrence's own field is readable, instead of
    // erroring ("self only allowed..." also gated event-field lookup).
    CHECK(code.find("click.position.x") != std::string::npos);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("integration: every merged-AST event has a linked resolved event", "[integration][events]") {
    auto build_dir = integration_build_dir() / "merged_ast_events_resolved";
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const std::string source =
        "module event_lookup_app\n"
        "use std.pointer as pointer\n"
        "use std.ui as ui\n"
        "\n"
        "event Turn:\n"
        "    rotation: quat\n"
        "\n"
        "trait Marker\n"
        "\n"
        "entity Spot:\n"
        "    Marker\n"
        "\n"
        "rule Listen:\n"
        "    each:\n"
        "        Marker\n"
        "    on pointer.Click as click:\n"
        "        emit Turn\n";

    ProgramNode merged_ast;
    auto merged = link_with_stdlib(source, "event_lookup_app", build_dir, merged_ast);
    REQUIRE(merged.has_value());

    std::size_t local_events    = 0;
    std::size_t imported_events = 0;
    for (const auto& decl : merged_ast.declarations) {
        const auto* event = std::get_if<EventNode>(&decl);
        if (event == nullptr) {
            continue;
        }
        INFO(event->name);
        REQUIRE(event->resolved_event_id.has_value());
        const auto found = std::ranges::any_of(merged->events, [&](const auto& entry) {
            return entry.second.symbol_id.has_value() && *entry.second.symbol_id == *event->resolved_event_id;
        });
        CHECK(found);
        ++(event->resolved_event_id->module.name == "event_lookup_app" ? local_events : imported_events);
    }
    CHECK(local_events == 1);
    CHECK(imported_events > 0);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("integration: linked 3D editor program emits raycast glue and 3D rig", "[integration][editor][canonical]") {
    auto build_dir = integration_build_dir() / "editor_glue_3d";
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const std::string source =
        "module editor3d_app\n"
        "use std.transform.volume as tv\n"
        "use std.render.models as models\n"
        "use std.camera.volume as cam3d\n"
        "use std.camera.viewport as vp\n"
        "use std.editor as editor\n"
        "\n"
        "asset Bot: model = \"bot.glb\"\n"
        "\n"
        "pub template Robot:\n"
        "    tv.WorldTransform\n"
        "    models.ModelRenderer:\n"
        "        model = Bot\n"
        "        visible = true\n"
        "\n"
        "pub entity MainCamera:\n"
        "    tv.WorldTransform\n"
        "    cam3d.Camera:\n"
        "        fov_y = 60.0\n"
        "    vp.Viewport\n";

    ProgramNode merged_ast;
    auto merged = link_with_stdlib(source, "editor3d_app", build_dir, merged_ast);
    REQUIRE(merged.has_value());

    const auto code = CppEnttCodegen::generate(*merged);

    // Raycast and spawn impls with resolved volume component names.
    CHECK(code.find("register_editor_raycast_impl") != std::string::npos);
    CHECK(code.find("register_editor_spawn_impl") != std::string::npos);
    CHECK(code.find("reg.view<::cactus_gen::stdlib::transform::volume::WorldTransform, "
                    "::cactus_gen::stdlib::render::models::ModelRenderer>") != std::string::npos);
    CHECK(code.find("wt->position = pos3d") != std::string::npos);

    // 3D rig branch of camera_enter and the 3D viewport camera helper.
    CHECK(code.find("if (use_3d)") != std::string::npos);
    CHECK(code.find("EditorCamera3D{.focus") != std::string::npos);
    CHECK(code.find("set_active_camera_3d") != std::string::npos);

    // No 2D glue for a volume-only root program.
    CHECK(code.find("register_editor_hit_test_impl") == std::string::npos);
    CHECK(code.find("EditorCamera2D{.view_center") == std::string::npos);
    // A restore may bring a flat-camera viewport, and its flat camera wins there.
    CHECK(code.find("const bool cactus_gen_flat = registry.all_of<::cactus_gen::stdlib::camera::flat::Camera>(cactus_gen_vp_ent);") !=
          std::string::npos);

    // Dimensionality is deterministic across runs.
    CHECK(code == CppEnttCodegen::generate(*merged));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("integration: proposal frame graph and contracted handlers lower end to end",
          "[integration][runtime-phases][handler-contract][8.2]") {
    ErrorReporter errors;
    const auto fixture_path = fs::path(CACTUS_TEST_FIXTURES_DIR) / "runtime_phase_contracts.cactus";
    std::ifstream fixture(fixture_path);
    REQUIRE(fixture.good());
    std::ostringstream fixture_source;
    fixture_source << fixture.rdbuf();
    ProgramNode fixture_ast;
    auto decorated = compile_source(fixture_source.str(), fixture_path.string(), fixture_ast, errors);

    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(decorated.has_value());
    REQUIRE(decorated->execution_graph.phases.size() == 5);
    REQUIRE(decorated->execution_graph.handlers.size() == 5);

    const auto handler = [](const std::string& rule, HandlerTriggerKind kind, const std::string& trigger) {
        return HandlerIdentity{
            .rule    = make_symbol_id(SymbolKind::Rule, "runtime_phase_contracts", rule),
            .trigger = ResolvedHandlerTrigger{
                .kind   = kind,
                .symbol = make_symbol_id(kind == HandlerTriggerKind::Phase ? SymbolKind::Phase : SymbolKind::Event,
                                         "runtime_phase_contracts",
                                         trigger)}};
    };
    const auto find_handler = [&](const HandlerIdentity& identity) -> const HandlerNode* {
        const auto it = std::ranges::find_if(decorated->execution_graph.handlers,
                                             [&](const HandlerNode& node) { return node.identity == identity; });
        return it == decorated->execution_graph.handlers.end() ? nullptr : &*it;
    };

    const auto* input = find_handler(handler("InputSource", HandlerTriggerKind::Phase, "input"));
    REQUIRE(input != nullptr);
    CHECK(input->contract.is_selectionless());
    CHECK(input->contract.emits.size() == 1);
    CHECK(input->contract.effects == std::unordered_set<std::string>{"input"});

    const auto* movement = find_handler(handler("NativeMovement", HandlerTriggerKind::Phase, "fixed_tick"));
    REQUIRE(movement != nullptr);
    CHECK_FALSE(movement->contract.is_selectionless());
    CHECK(movement->contract.reads ==
          std::unordered_set<SymbolId>{make_symbol_id(SymbolKind::Trait, "runtime_phase_contracts", "Position"),
                                       make_symbol_id(SymbolKind::Trait, "runtime_phase_contracts", "Velocity")});
    CHECK(movement->contract.writes.size() == 1);
    CHECK(movement->contract.emits.size() == 1);
    CHECK(movement->contract.commands.size() == 1);
    CHECK(movement->contract.effects == std::unordered_set<std::string>{"physics"});

    const auto* renderer = find_handler(handler("SpriteRenderer", HandlerTriggerKind::Phase, "render"));
    REQUIRE(renderer != nullptr);
    CHECK(renderer->contract.reads.size() == 2);
    CHECK(renderer->contract.effects == std::unordered_set<std::string>{"graphics"});

    const auto* audio = find_handler(handler("AudioOutput", HandlerTriggerKind::Event, "SoundRequested"));
    REQUIRE(audio != nullptr);
    CHECK(audio->contract.is_selectionless());
    CHECK(audio->contract.effects == std::unordered_set<std::string>{"audio"});

    const auto code = CppEnttCodegen::generate(*decorated);
    CHECK(code.find("generated_inject_external_event(::cactus_gen::runtime_phase_contracts::frameEvent occurrence)") !=
          std::string::npos);
    CHECK(code.find("::cactus_gen::runtime_phase_contracts::NativeMovement::on(phase") != std::string::npos);
    CHECK(code.find("::cactus_gen::runtime_phase_contracts::SpriteRenderer::on(phase") != std::string::npos);
    CHECK(code.find("::cactus_gen::runtime_phase_contracts::InputSource::on(phase") != std::string::npos);
    CHECK(code.find("void on(const ::cactus_gen::runtime_phase_contracts::SoundRequestedEvent& trigger") !=
          std::string::npos);
}


// ── Collider queries (add-volume-shape-queries) ─────────────────────────────

TEST_CASE("integration: collider queries lower to runtime kernels over program-built shapes",
          "[integration][codegen-entt][stdlib-physics]") {
    auto build_dir = integration_build_dir() / "collider_queries";
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const std::string source =
        "module collider_codegen\n"
        "use std.core\n"
        "use std.transform.volume as tv\n"
        "use std.physics.volume as physics\n"
        "trait Bullet:\n"
        "    var velocity: vec3 = vec3(0.0, 0.0, 0.0)\n"
        "    var hits: int = 0\n"
        "trait Wall\n"
        "event Scraped\n"
        "entity Shot:\n"
        "    Bullet\n"
        "    tv.WorldTransform\n"
        "entity Barrier:\n"
        "    Wall\n"
        "    tv.WorldTransform\n"
        "    physics.Collider\n"
        "    physics.BoxCollider\n"
        "rule MoveBullets:\n"
        "    pairs:\n"
        "        bullet:\n"
        "            Bullet\n"
        "            tv.WorldTransform\n"
        "        target:\n"
        "            physics.Collider\n"
        "    reduce per bullet:\n"
        "        first = first_hit(physics.sweep(bullet, bullet[Bullet].velocity * fixed_tick.dt, target))\n"
        "    on fixed_tick:\n"
        "        if first.hit:\n"
        "            bullet[Bullet].hits += 1\n"
        "rule TouchWalls:\n"
        "    pairs:\n"
        "        bullet:\n"
        "            Bullet\n"
        "        wall:\n"
        "            Wall\n"
        "            physics.Collider\n"
        "            physics.BoxCollider\n"
        "    where:\n"
        "        physics.touching(bullet, wall)\n"
        "    on fixed_tick:\n"
        "        emit Scraped to bullet\n";

    ProgramNode merged_ast;
    auto merged = link_with_stdlib(source, "collider_codegen", build_dir, merged_ast);
    REQUIRE(merged.has_value());
    const auto code = CppEnttCodegen::generate(*merged);

    SECTION("the shape lookup names the program's component types") {
        const auto lookup = code.find("cactus_collider_shape_of(entt::registry& registry, entt::entity entity)");
        REQUIRE(lookup != std::string::npos);
        CHECK(code.find("registry.try_get<::cactus_gen::stdlib::transform::volume::WorldTransform>(entity)") !=
              std::string::npos);
        CHECK(code.find("registry.try_get<::cactus_gen::stdlib::physics::volume::Collider>(entity)") !=
              std::string::npos);
        // Box, then Capsule, then Sphere when a runtime add leaves two shapes.
        const auto box =
            code.find("registry.all_of<::cactus_gen::stdlib::physics::volume::BoxCollider>(entity)", lookup);
        const auto capsule =
            code.find("registry.all_of<::cactus_gen::stdlib::physics::volume::CapsuleCollider>(entity)", lookup);
        REQUIRE(box != std::string::npos);
        REQUIRE(capsule != std::string::npos);
        CHECK(box < capsule);
        CHECK(code.find("cactus::runtime::physics::sphere_shape(") != std::string::npos);
        CHECK(code.find("cactus::runtime::physics::capsule_shape(") != std::string::npos);
    }
    SECTION("a binding naming one shape trait builds that kind directly") {
        CHECK(code.find("cactus_collider_touching(cactus_collider_shape_of(registry, bullet), "
                        "cactus_collider_shape_of_BoxCollider(registry, wall), bullet, wall)") != std::string::npos);
        CHECK(code.find("cactus::runtime::entt_backend::collider_proxy(wall, 0, ") != std::string::npos);
    }
    SECTION("sweep lowers to the runtime kernel over cached group shapes and indexed targets") {
        CHECK(code.find("cactus_collider_sweep(cactus_shape_of_bullet(bullet), ") != std::string::npos);
        CHECK(code.find("cactus_collider_shape_of(registry, target), bullet, target)") != std::string::npos);
        CHECK(code.find("cactus::runtime::entt_backend::collider_proxy(bullet, 0, ") != std::string::npos);
        CHECK(code.find("cactus_index_target.candidates(") != std::string::npos);
    }
    SECTION("first_hit folds with strict < from the miss identity") {
        CHECK(code.find("::cactus_gen::stdlib::physics::volume::SweepHit first = cactus_collider_sweep_miss();") !=
              std::string::npos);
        CHECK(code.find("if (cactus_value.hit && (!cactus_acc.first.hit || cactus_value.t < cactus_acc.first.t))") !=
              std::string::npos);
    }

    fs::remove_all(build_dir, ec);
}

// Every example program: each .cactus file outside build/ that no sibling
// file imports, since an imported module is a library of its example.
// The store key the index in `function`'s body passes to reset, or "" when it has none.
static std::string static_store_key(const std::string& code, const std::string& function) {
    const auto body = code.find("void " + function + "(entt::registry& registry");
    REQUIRE(body != std::string::npos);
    const std::string mark = "shared_static_store<";
    const auto at          = code.find(mark, body);
    const auto next_body   = code.find("\nvoid ", body + 1);
    if (at == std::string::npos || (next_body != std::string::npos && at > next_body)) {
        return "";
    }
    return code.substr(at + mark.size(), code.find('>', at) - at - mark.size());
}

static std::string linked_index_program(const std::string& name, const std::string& body) {
    auto build_dir = integration_build_dir() / name;
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    const std::string source = "module " + name +
                               "\n"
                               "use std.core\n"
                               "use std.transform.volume as tv\n"
                               "use std.physics.volume as physics\n"
                               "trait Bullet\n"
                               "trait Wall\n"
                               "trait Crate\n"
                               "trait Solid\n"
                               "event Scraped\n"
                               "entity Shot:\n"
                               "    Bullet\n"
                               "    tv.WorldTransform\n" +
                               body;
    ProgramNode merged_ast;
    auto merged = link_with_stdlib(source, name, build_dir, merged_ast);
    REQUIRE(merged.has_value());
    auto code = CppEnttCodegen::generate(*merged);
    fs::remove_all(build_dir, ec);
    return code;
}

static std::string touch_rule(const std::string& rule, const std::string& traits) {
    return "rule " + rule +
           ":\n"
           "    pairs:\n"
           "        bullet:\n"
           "            Bullet\n"
           "        wall:\n" +
           traits +
           "            physics.Collider\n"
           "            physics.BoxCollider\n"
           "    where:\n"
           "        physics.touching(bullet, wall)\n"
           "    on fixed_tick:\n"
           "        emit Scraped to bullet\n";
}

TEST_CASE("integration: constant collider sizes give a spatial index its cell size at compile time",
          "[integration][codegen-entt][binding-index]") {
    const auto code = linked_index_program("constant_cells",
                                           "entity NorthWall:\n"
                                           "    Wall\n"
                                           "    tv.WorldTransform\n"
                                           "    physics.Collider\n"
                                           "    physics.BoxCollider:\n"
                                           "        size = vec3(30.5, 3.0, 0.5)\n"
                                           "entity Pillar:\n"
                                           "    Wall\n"
                                           "    tv.WorldTransform\n"
                                           "    physics.Collider\n"
                                           "    physics.BoxCollider\n" +
                                               touch_rule("TouchWalls", "            Wall\n"));
    const auto reset = code.find("cactus_index_wall.reset(registry, ");
    REQUIRE(reset != std::string::npos);
    const auto line = code.substr(reset, code.find(";\n", reset) - reset);
    CHECK(line.contains("cactus::runtime::entt_backend::median_extent(std::array{"));
    CHECK(line.contains("box_extent(vec3(30.5F, 3.0F, 0.5F))"));
    CHECK(line.contains("box_extent(::cactus_gen::stdlib::physics::volume::BoxCollider{}.size)"));
    CHECK_FALSE(code.contains(", 2.0F);\n"));
    CHECK_FALSE(code.contains("@CACTUS_STATIC_STORE"));
}

TEST_CASE("integration: collider sizes known only at runtime leave the cell size to the first build",
          "[integration][codegen-entt][binding-index]") {
    const auto code = linked_index_program("runtime_cells",
                                           "template Block(size: float):\n"
                                           "    Wall\n"
                                           "    tv.WorldTransform\n"
                                           "    physics.Collider\n"
                                           "    physics.BoxCollider:\n"
                                           "        size = vec3(size, size, size)\n"
                                           "rule Build:\n"
                                           "    each:\n"
                                           "        Bullet\n"
                                           "    on added Bullet:\n"
                                           "        spawn Block(size = 2.0)\n" +
                                               touch_rule("TouchWalls", "            Wall\n"));
    const auto reset = code.find("cactus_index_wall.reset(registry, ");
    REQUIRE(reset != std::string::npos);
    const auto line = code.substr(reset, code.find(";\n", reset) - reset);
    CHECK(line.ends_with(", 0.0F)"));
    CHECK_FALSE(line.contains("median_extent"));
}

TEST_CASE("integration: spatial indexes with the same bounds code share a static store when their members overlap",
          "[integration][codegen-entt][binding-index]") {
    const auto code = linked_index_program("shared_stores",
                                           "entity Gate:\n"
                                           "    Wall\n"
                                           "    Solid\n"
                                           "    tv.WorldTransform\n"
                                           "    physics.Collider\n"
                                           "    physics.BoxCollider\n"
                                           "entity Box:\n"
                                           "    Crate\n"
                                           "    tv.WorldTransform\n"
                                           "    physics.Collider\n"
                                           "    physics.BoxCollider\n" +
                                               touch_rule("TouchWalls", "            Wall\n") +
                                               touch_rule("TouchSolids", "            Solid\n") +
                                               touch_rule("TouchCrates", "            Crate\n"));
    const auto walls  = static_store_key(code, "touch_walls_on");
    const auto solids = static_store_key(code, "touch_solids_on");
    const auto crates = static_store_key(code, "touch_crates_on");
    REQUIRE_FALSE(walls.empty());
    CHECK(walls == solids);
    CHECK(walls != crates);
    // Each index is still its own: its members come from its own filter.
    CHECK(code.contains("registry.view<::cactus_gen::shared_stores::Wall, "));
    CHECK(code.contains("registry.view<::cactus_gen::shared_stores::Solid, "));
}

static std::vector<fs::path> example_program_roots(const fs::path& examples) {
    std::vector<fs::path> files;
    std::set<fs::path> imported;
    const std::regex use_line(R"(^use ([A-Za-z_][A-Za-z0-9_]*)\s*$)");
    for (const auto& entry : fs::recursive_directory_iterator(examples)) {
        const auto relative = fs::relative(entry.path(), examples).generic_string();
        if (entry.path().extension() != ".cactus" || relative.contains("build/")) {
            continue;
        }
        files.push_back(entry.path());
        std::ifstream ifs(entry.path());
        for (std::string line; std::getline(ifs, line);) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (std::smatch match; std::regex_match(line, match, use_line)) {
                imported.insert(entry.path().parent_path() / (match[1].str() + ".cactus"));
            }
        }
    }
    std::erase_if(files, [&](const fs::path& file) { return imported.contains(file); });
    return files;
}

// Lists every delayed delivery edge of each example and fixture program. Run by hand with
// `test_multi_module_integration "[delivery-survey]"` when cycle rules change.

// The text of the generated function definition whose signature starts with `signature`.
static std::string function_body(const std::string& code, const std::string& signature) {
    auto start = code.find(signature);
    while (start != std::string::npos && code.find(";\n", start) < code.find('{', start)) {
        start = code.find(signature, start + 1);
    }
    if (start == std::string::npos) {
        return {};
    }
    return code.substr(start, code.find("\n}\n", start) - start);
}

TEST_CASE("integration: std.ui arrangement reads draw orders from one paint-order traversal",
          "[integration][ui][hierarchy]") {
    auto build_dir = integration_build_dir() / "ui_paint_order_cache";
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const std::string source =
        "module paint_order_app\n"
        "use std.ui as ui\n"
        "\n"
        "pub extern event restack\n"
        "\n"
        "trait Order:\n"
        "    var value: int = 0\n"
        "\n"
        "rule Restack:\n"
        "    each:\n"
        "        ui.Node as node\n"
        "        Order as order\n"
        "    on restack:\n"
        "        node.z_index = order.value\n"
        "        order.value = ui.stacking_order(of = self)\n"
        "\n"
        "trait Seen:\n"
        "    var value: int = 0\n"
        "\n"
        "rule Observe:\n"
        "    each:\n"
        "        Seen as seen\n"
        "    after: Restack\n"
        "    on restack:\n"
        "        seen.value = ui.stacking_order(of = self)\n"
        "\n"
        "pub entity Panel:\n"
        "    ui.Node\n"
        "    Order\n"
        "    Seen\n";

    ProgramNode merged_ast;
    auto merged = link_with_stdlib(source, "paint_order_app", build_dir, merged_ast);
    REQUIRE(merged.has_value());
    const auto code = CppEnttCodegen::generate(*merged);

    const auto arrange = function_body(code, "void arrange_ui_on(");
    REQUIRE_FALSE(arrange.empty());
    CHECK(arrange.contains("static thread_local cactus::runtime::entt_backend::HierarchyPaintOrder cactus_paint_order;"));
    CHECK(arrange.contains("const auto cactus_paint_pass = cactus_paint_order.pass();"));
    CHECK(arrange.contains("cactus_paint_order.order_of(registry, "));
    CHECK_FALSE(arrange.contains("hierarchy_stacking_order("));
    CHECK_FALSE(arrange.contains("hierarchy_children("));

    const auto restack = function_body(code, "void restack_on(");
    REQUIRE_FALSE(restack.empty());
    CHECK(restack.contains("cactus::runtime::entt_backend::hierarchy_stacking_order(registry, "));
    CHECK_FALSE(restack.contains("HierarchyPaintOrder"));

    const auto observe = function_body(code, "void observe_on(");
    REQUIRE_FALSE(observe.empty());
    CHECK(observe.contains("cactus_paint_order.order_of(registry, "));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("survey: delayed delivery edges of every example and fixture", "[.][delivery-survey]") {
    const auto examples = stdlib_dir().parent_path() / "examples";
    auto roots = example_program_roots(examples);
    for (const auto& entry : fs::directory_iterator(CACTUS_TEST_FIXTURES_DIR)) {
        if (entry.path().extension() == ".cactus") {
            roots.push_back(entry.path());
        }
    }
    std::ranges::sort(roots);
    for (const auto& root : roots) {
        DYNAMIC_SECTION(fs::relative(root, examples).generic_string()) {
            std::ifstream ifs(root);
            std::ostringstream source;
            source << ifs.rdbuf();
            const auto text  = source.str();
            const auto start = text.find("module ") + 7;
            const auto name  = text.substr(start, text.find_first_of("\r\n", start) - start);
            ProgramNode merged_ast;
            const auto program = link_with_stdlib(text, name, integration_build_dir() / "delivery_survey", merged_ast,
                                                  root.parent_path());
            REQUIRE(program.has_value());
            const auto& graph = program->execution_graph;
            std::ostringstream report;
            for (const auto& edge : graph.event_flows) {
                if (edge.delayed) {
                    report << "  event " << make_canonical_id(edge.event) << ": " << edge.producer.canonical_id()
                           << " -> " << edge.consumer.canonical_id() << "\n";
                }
            }
            for (const auto& edge : graph.lifecycle_flows) {
                if (edge.delayed) {
                    report << "  " << (edge.added ? "added " : "removed ") << make_canonical_id(edge.trait) << ": "
                           << edge.producer.canonical_id() << " -> " << edge.consumer.canonical_id() << "\n";
                }
            }
            std::cout << fs::relative(root, examples).generic_string() << "\n"
                      << (report.view().empty() ? std::string("  (no delayed edge)\n") : report.str());
            std::error_code ec;
            fs::remove_all(integration_build_dir() / "delivery_survey", ec);
        }
    }
}

static std::string describe_fields(const FieldAccess& access) {
    if (access.all) {
        return "*";
    }
    std::string text;
    for (const auto& field : access.fields) {
        text += (text.empty() ? "" : ",") + field;
    }
    return text;
}

static std::string describe_field_table(const std::unordered_map<SymbolId, FieldAccess>& table) {
    std::vector<std::string> entries;
    for (const auto& [trait, access] : table) {
        entries.push_back(make_canonical_id(trait) + "{" + describe_fields(access) + "}");
    }
    std::ranges::sort(entries);
    std::string text;
    for (const auto& entry : entries) {
        text += " " + entry;
    }
    return text;
}

static std::string describe_named_table(const NamedFieldTable& table) {
    std::vector<std::string> entries;
    for (const auto& [entity, traits] : table) {
        entries.push_back(make_canonical_id(entity) + ":" + describe_field_table(traits));
    }
    std::ranges::sort(entries);
    std::string text;
    for (const auto& entry : entries) {
        text += " [" + entry + "]";
    }
    return text;
}

static std::string describe_where_contract(const HandlerContract& contract) {
    std::ostringstream out;
    std::vector<std::string> reads;
    for (const auto& trait : contract.reads) {
        reads.push_back(make_canonical_id(trait));
    }
    std::ranges::sort(reads);
    out << "    reads:";
    for (const auto& read : reads) {
        out << " " << read;
    }
    out << "\n    read_fields:" << describe_field_table(contract.read_fields) << "\n";
    out << "    write_fields:" << describe_field_table(contract.write_fields) << "\n";
    std::vector<std::string> kinds;
    for (const auto& [trait, fields] : contract.write_kinds) {
        for (const auto& [field, kind] : fields) {
            kinds.push_back(make_canonical_id(trait) + "." + field + "=" + std::to_string(static_cast<int>(kind.kind)) +
                            "/" + std::to_string(static_cast<int>(kind.op)));
        }
    }
    std::ranges::sort(kinds);
    out << "    write_kinds:";
    for (const auto& kind : kinds) {
        out << " " << kind;
    }
    std::vector<std::string> bound;
    for (const auto& access : contract.bound_reads) {
        bound.push_back(std::to_string(access.binding_index) + ":" + make_canonical_id(access.trait));
    }
    std::ranges::sort(bound);
    out << "\n    bound_reads:";
    for (const auto& entry : bound) {
        out << " " << entry;
    }
    out << "\n    named_reads:" << describe_named_table(contract.named_reads) << "\n";
    out << "    named_writes:" << describe_named_table(contract.named_writes) << "\n";
    out << "    named_requirements:";
    for (const auto& requirement : contract.named_requirements) {
        out << " " << make_canonical_id(requirement.entity) << "/" << make_canonical_id(requirement.trait);
    }
    out << "\n    iteration_order: " << (contract.iteration_order == IterationOrder::Creation ? "creation" : "free")
        << "\n";
    return out.str();
}

// Contracts of every handler whose rule has `where:`, across examples and fixtures.
// On an intended contract change, copy the actual file the test writes over the baseline.
TEST_CASE("integration: where: rule contracts match the recorded baseline", "[integration][where-baseline]") {
    const auto examples = stdlib_dir().parent_path() / "examples";
    auto roots = example_program_roots(examples);
    for (const auto& entry : fs::directory_iterator(CACTUS_TEST_FIXTURES_DIR)) {
        if (entry.path().extension() == ".cactus") {
            roots.push_back(entry.path());
        }
    }
    std::ranges::sort(roots);
    std::map<std::string, std::string> contracts;
    for (const auto& root : roots) {
        std::ifstream ifs(root);
        std::ostringstream source;
        source << ifs.rdbuf();
        const auto text = source.str();
        if (!text.contains("where:") && !text.contains("std.collision")) {
            continue;
        }
        const auto start = text.find("module ") + 7;
        const auto name  = text.substr(start, text.find_first_of("\r\n", start) - start);
        ProgramNode merged_ast;
        const auto program = link_with_stdlib(text, name, integration_build_dir() / "where_baseline", merged_ast,
                                              root.parent_path());
        REQUIRE(program.has_value());
        std::unordered_set<SymbolId> where_rules;
        for (const auto& decl : merged_ast.declarations) {
            const auto* rule = std::get_if<RuleNode>(&decl);
            if (rule != nullptr && rule->where_clause.has_value() && rule->resolved_rule_id.has_value()) {
                where_rules.insert(*rule->resolved_rule_id);
            }
        }
        for (const auto& handler : program->execution_graph.handlers) {
            if (where_rules.contains(handler.identity.rule)) {
                contracts.emplace(root.filename().generic_string() + " " + root.parent_path().filename().generic_string() +
                                      " " + handler.identity.canonical_id(),
                                  describe_where_contract(handler.contract));
            }
        }
        std::error_code ec;
        fs::remove_all(integration_build_dir() / "where_baseline", ec);
    }
    std::ostringstream actual;
    for (const auto& [handler, contract] : contracts) {
        actual << handler << "\n" << contract;
    }
    const auto baseline_path = fs::path(CACTUS_TEST_FIXTURES_DIR) / "where_contract_baseline.txt";
    const auto actual_path = fs::temp_directory_path() / "where_contract_actual.txt";
    std::ofstream(actual_path, std::ios::binary) << actual.str();
    INFO("actual contracts written to " << actual_path.string());
    std::ifstream baseline_file(baseline_path, std::ios::binary);
    REQUIRE(baseline_file.good());
    std::ostringstream expected;
    expected << baseline_file.rdbuf();
    // A checkout may convert the baseline to CRLF.
    auto expected_text = expected.str();
    std::erase(expected_text, '\r');
    CHECK(actual.str() == expected_text);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity,bugprone-unchecked-optional-access)
