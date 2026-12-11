#include "common/codegen_error.hpp"
#include "common/error_reporter.hpp"
#include "common/template_metadata.hpp"
#include "frontend/cost_report.hpp"
#include "frontend/lexer.hpp"
#include "frontend/module_artifact.hpp"
#include "frontend/module_resolver.hpp"
#include "frontend/parallel_batches.hpp"
#include "frontend/parser.hpp"
#include "frontend/program_linker.hpp"
#include "frontend/semantic_analyzer.hpp"
#include "frontend/symbol_identity.hpp"

#include "backends/cpp-entt/cpp_entt_codegen.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

// ── Helpers ──────────────────────────────────────────────────────────────────

static void print_usage(const char* program) {
    std::cerr << "Usage: " << program << " <input.cactus> [options]\n"
              << "\nOptions:\n"
              << "  --backend <cpp-entt>                Code generation backend (default: cpp-entt)\n"
              << "  --output <file>                      Output file (default: stdout)\n"
              << "  --module-path <dir>                  Additional module search directory (repeatable)\n"
              << "  --warnings-as-errors                 Fail the build, generating nothing, if any warning is reported\n"
              << "  --report-cost                        Print each root's handlers with their cost terms\n"
              << "  --explain-rule <module.Rule>         Print one rule's static facts and generate nothing\n"
              << "  --parallel-handlers                  Run independent phase handlers on worker threads\n"
              << "  --trace-rules                        Record what each rule does at run time\n"
              << "  --force-row-stage                    Test only: evaluate every clause expression per row\n"
              << "  --no-indexed-joins                   Test only: rebuild every pair pass from full snapshots\n"
              << "  --force-hashed-keys                  Test only: hash every equality index key\n"
              << "  --no-shared-stores                   Test only: give each spatial index its own static store\n"
              << "  --grid-cell-size=<v>                 Test only: use this cell size for every spatial index\n"
              << "  --retain-all-construction            Test only: keep a construction copy of every trait\n"
              << "  --contract-audit                     Test only: check each handler access against its contract\n"
              << "  --help                               Show this help message\n";
}

static const char* level_name(cactus::DiagnosticLevel level) {
    switch (level) {
        case cactus::DiagnosticLevel::Error:
            return "error";
        case cactus::DiagnosticLevel::Warning:
            return "warning";
        case cactus::DiagnosticLevel::Info:
            return "info";
    }
    std::unreachable();
}

static int& printed_warnings() {
    static int count = 0;
    return count;
}

static void print_errors(const cactus::ErrorReporter& errors) {
    printed_warnings() += errors.warning_count();
    for (const auto& d : errors.diagnostics()) {
        std::cerr << d.location.filename << ":" << d.location.line << ":" << d.location.column << ": "
                  << level_name(d.level) << ": " << d.message << "\n";
    }
}

/// Read, lex, and parse a source file. Returns nullptr on error.
static std::unique_ptr<cactus::ProgramNode> lex_and_parse(const std::string& path, cactus::ErrorReporter& errors) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        errors.error({}, "cannot open file '" + path + "'");
        return nullptr;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    std::string source = ss.str();

    cactus::Lexer lexer(source, path, errors);
    auto tokens = lexer.tokenize();
    if (errors.has_errors()) {
        return nullptr;
    }

    cactus::Parser parser(std::move(tokens), errors);
    auto prog = std::make_unique<cactus::ProgramNode>(parser.parse_program());
    if (errors.has_errors()) {
        return nullptr;
    }
    return prog;
}

/// Returns true if program has any `use` declarations.
static bool has_use_declarations(const cactus::ProgramNode& prog) {
    return std::ranges::any_of(prog.declarations,
                               [](const auto& decl) { return std::holds_alternative<cactus::UseNode>(decl); });
}

/// Validate the root file's explicit module declaration on CLI paths that may
/// otherwise skip ModuleResolver (for example, single-module builds with no use
/// declarations).
static bool validate_root_module_declaration(const std::string& input_file,
                                             const cactus::ProgramNode& root_prog,
                                             cactus::ErrorReporter& errors) {
    std::error_code ec;
    const auto canonical_input = fs::canonical(input_file, ec);
    if (ec) {
        errors.error({}, "cannot resolve input file '" + input_file + "': " + ec.message());
        return false;
    }

    const auto inferred_name =
        cactus::ModuleResolver::infer_module_name(canonical_input.parent_path(), canonical_input);
    cactus::ModuleResolver validator(errors);
    return validator.validate_module_name(root_prog, inferred_name, canonical_input);
}

static bool compile_implicit_std_core(const fs::path& build_dir,
                                      const std::vector<fs::path>& search_paths,
                                      std::unordered_map<std::string, cactus::DecoratedProgram>& compiled,
                                      std::vector<fs::path>& artifact_paths,
                                      cactus::ProgramNode& merged_codegen_prog) {
    auto std_core_path = cactus::ModuleResolver::locate_file("std.core", search_paths);
    if (std_core_path.empty()) {
        return true;
    }

    cactus::ErrorReporter std_errors;
    auto std_prog = lex_and_parse(std_core_path.string(), std_errors);
    if (!std_prog || std_errors.has_errors()) {
        print_errors(std_errors);
        return false;
    }

    cactus::SemanticAnalyzer analyzer(std_errors);
    auto dec = analyzer.analyze(*std_prog);
    print_errors(std_errors);
    if (std_errors.has_errors()) {
        return false;
    }

    cactus::ErrorReporter art_errors;
    cactus::ModuleArtifact artifact(art_errors);
    const bool saved = artifact.save(dec, "std.core", build_dir);
    print_errors(art_errors);
    if (!saved) {
        return false;
    }

    artifact_paths.push_back(build_dir / "std.core.cmod");
    compiled["std.core"] = std::move(dec);

    // Preserve std.core's declaration ASTs for final codegen so its runtime
    // events, phases, traits, and rules (frame, phase graph, SceneCleanup,
    // etc.) are emitted even though it is precompiled and skipped in the
    // per-module merge loop below. Tag events with their source module so
    // emit_event uses the canonical module prefix.
    for (auto& decl : std_prog->declarations) {
        if (auto* ev = std::get_if<cactus::EventNode>(&decl)) {
            ev->module_name = "std.core";
        }
    }
    merged_codegen_prog.declarations.insert(merged_codegen_prog.declarations.end(),
                                            std::make_move_iterator(std_prog->declarations.begin()),
                                            std::make_move_iterator(std_prog->declarations.end()));
    return true;
}

/// Compiles one resolved module (lex, parse, semantic-analyze, save artifact,
/// merge into the codegen AST), updating `compiled`/`artifact_paths`/
/// `merged_codegen_prog` on success. Prints diagnostics and returns false on
/// any failure.
static bool compile_module(const cactus::ModuleInfo& mod,
                           const fs::path& build_dir,
                           std::unordered_map<std::string, cactus::DecoratedProgram>& compiled,
                           std::vector<fs::path>& artifact_paths,
                           cactus::ProgramNode& merged_codegen_prog) {
    // Lex + parse module file
    cactus::ErrorReporter mod_errors;
    auto mod_prog = lex_and_parse(mod.file_path.string(), mod_errors);
    if (!mod_prog || mod_errors.has_errors()) {
        print_errors(mod_errors);
        return false;
    }

    // Build ModuleImports from already-compiled dependencies.
    // Register each dependency under the same qualifier the source uses:
    // either the module name itself, or the `use ... as alias` alias.
    cactus::ModuleImports imports;
    auto std_core_it = compiled.find("std.core");
    if (std_core_it != compiled.end() && mod.qualified_name != "std.core") {
        auto syms = cactus::ModuleArtifact::extract_pub_symbols("std.core", std_core_it->second);
        imports.add("std.core", std::move(syms), {}, std_core_it->second.non_pub_templates);
    }
    auto qualifiers_for_dependency = [&mod_prog](const std::string& dep_name) {
        std::vector<std::string> qualifiers;
        for (const auto& decl : mod_prog->declarations) {
            const auto* use = std::get_if<cactus::UseNode>(&decl);
            if (use != nullptr && use->module_name == dep_name) {
                qualifiers.push_back(use->alias.value_or(use->module_name));
            }
        }
        if (qualifiers.empty()) {
            qualifiers.push_back(dep_name);
        }
        return qualifiers;
    };
    for (const auto& dep_name : mod.dependencies) {
        auto it = compiled.find(dep_name);
        if (it == compiled.end()) {
            continue;
        }
        for (const auto& qualifier : qualifiers_for_dependency(dep_name)) {
            auto syms = cactus::ModuleArtifact::extract_pub_symbols(dep_name, it->second);
            imports.add(qualifier, std::move(syms), {}, it->second.non_pub_templates);
        }
    }

    // Semantic analyze
    cactus::SemanticAnalyzer analyzer(mod_errors);
    auto dec = analyzer.analyze(*mod_prog, imports);
    print_errors(mod_errors);
    if (mod_errors.has_errors()) {
        return false;
    }

    // Save artifact
    cactus::ErrorReporter art_errors;
    cactus::ModuleArtifact artifact(art_errors);
    const bool saved = artifact.save(dec, mod.qualified_name, build_dir);
    print_errors(art_errors);
    if (!saved) {
        return false;
    }
    artifact_paths.push_back(build_dir / (mod.qualified_name + ".cmod"));

    // Preserve full declaration ASTs for final codegen so imported
    // units/rules/extern rules from stdlib modules are also emitted.
    // Tag events with their source module so emit_event can use the canonical module prefix.
    for (auto& decl : mod_prog->declarations) {
        if (auto* ev = std::get_if<cactus::EventNode>(&decl)) {
            ev->module_name = mod.qualified_name;
        }
    }
    merged_codegen_prog.declarations.insert(merged_codegen_prog.declarations.end(),
                                            std::make_move_iterator(mod_prog->declarations.begin()),
                                            std::make_move_iterator(mod_prog->declarations.end()));

    compiled[mod.qualified_name] = std::move(dec);
    return true;
}

/// Parsed CLI arguments (see print_usage for the flag reference).
struct CliArgs {
    std::string input_file;
    std::string backend = "cpp-entt";
    std::string output_file;
    std::vector<fs::path> module_paths;  // 6.1: --module-path flag
    bool force_row_stage = false;
    bool no_indexed_joins = false;
    bool force_hashed_keys = false;
    bool no_shared_stores = false;
    bool retain_all_construction = false;
    bool contract_audit          = false;
    bool no_projection_fusion    = false;
    bool always_sort_rows        = false;
    bool warnings_as_errors = false;
    bool parallel_handlers  = false;
    bool trace_rules        = false;
    bool report_cost        = false;
    std::optional<std::string> explain_rule;
    std::optional<std::string> grid_cell_size_text;
    std::optional<float> grid_cell_size;
};

constexpr std::string_view kGridCellSizeOption = "--grid-cell-size=";

[[nodiscard]] static std::optional<float> positive_number(std::string_view text) {
    const std::string value{text};
    char* end        = nullptr;
    const float size = std::strtof(value.c_str(), &end);
    if (value.empty() || *end != '\0' || !std::isfinite(size) || size <= 0.0F) {
        return std::nullopt;
    }
    return size;
}

// Exit code 1 when --grid-cell-size was given something other than a positive number.
static std::optional<int> read_grid_cell_size(CliArgs& out) {
    if (!out.grid_cell_size_text.has_value()) {
        return std::nullopt;
    }
    out.grid_cell_size = positive_number(*out.grid_cell_size_text);
    if (!out.grid_cell_size.has_value()) {
        std::cerr << "error: --grid-cell-size needs a positive number\n";
        return 1;
    }
    return std::nullopt;
}

// Sets the flag an option without a value names; false for any other argument.
static bool set_switch(const char* arg, CliArgs& out) {
    if (std::strcmp(arg, "--warnings-as-errors") == 0) {
        out.warnings_as_errors = true;
        return true;
    }
    if (std::strcmp(arg, "--report-cost") == 0) {
        out.report_cost = true;
        return true;
    }
    if (std::strcmp(arg, "--parallel-handlers") == 0) {
        out.parallel_handlers = true;
        return true;
    }
    if (std::strcmp(arg, "--trace-rules") == 0) {
        out.trace_rules = true;
        return true;
    }
    if (std::strcmp(arg, "--force-row-stage") == 0) {
        out.force_row_stage = true;
        return true;
    }
    if (std::strcmp(arg, "--no-indexed-joins") == 0) {
        out.no_indexed_joins = true;
        return true;
    }
    if (std::strcmp(arg, "--force-hashed-keys") == 0) {
        out.force_hashed_keys = true;
        return true;
    }
    if (std::strcmp(arg, "--no-shared-stores") == 0) {
        out.no_shared_stores = true;
        return true;
    }
    if (std::strcmp(arg, "--retain-all-construction") == 0) {
        out.retain_all_construction = true;
        return true;
    }
    if (std::strcmp(arg, "--contract-audit") == 0) {
        out.contract_audit = true;
        return true;
    }
    if (std::strcmp(arg, "--no-projection-fusion") == 0) {
        out.no_projection_fusion = true;
        return true;
    }
    if (std::strcmp(arg, "--always-sort-rows") == 0) {
        out.always_sort_rows = true;
        return true;
    }
    if (std::string_view{arg}.starts_with(kGridCellSizeOption)) {
        out.grid_cell_size_text = std::string{std::string_view{arg}.substr(kGridCellSizeOption.size())};
        return true;
    }
    return false;
}

static bool takes_value(std::string_view option) {
    return option == "--backend" || option == "--output" || option == "-o" || option == "--module-path" ||
           option == "--explain-rule";
}

static void set_value(std::string_view option, const char* value, CliArgs& out) {
    if (option == "--backend") {
        out.backend = value;
    } else if (option == "--output" || option == "-o") {
        out.output_file = value;
    } else if (option == "--explain-rule") {
        out.explain_rule = value;
    } else {
        out.module_paths.emplace_back(value);
    }
}

/// Parses argv into `out`. Returns an exit code if main() should return
/// immediately (0 for --help, 1 for a usage error), or nullopt to continue.
static std::optional<int> parse_cli_args(int argc, char** argv, CliArgs& out) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        }
        if (set_switch(argv[i], out)) {
            continue;
        }
        const std::string_view arg{argv[i]};
        if (takes_value(arg)) {
            if (i + 1 >= argc) {
                std::cerr << "error: " << arg << " requires an argument\n";
                return 1;
            }
            set_value(arg, argv[++i], out);
        } else if (arg.starts_with('-')) {
            std::cerr << "error: unknown option '" << arg << "'\n";
            return 1;
        } else {
            out.input_file = arg;
        }
    }

    if (out.backend != "cpp-entt") {
        std::cerr << "error: unknown backend '" << out.backend << "' (use cpp-entt)\n";
        return 1;
    }
    if (out.input_file.empty()) {
        std::cerr << "error: no input file specified\n";
        return 1;
    }
    // Worker threads would interleave trace records, so a trace would no longer be deterministic.
    if (out.trace_rules && out.parallel_handlers) {
        std::cerr << "error: --trace-rules can't be combined with --parallel-handlers\n";
        return 1;
    }
    return read_grid_cell_size(out);
}

static std::unique_ptr<cactus::ProgramNode> compile_multi_module_pipeline(const std::string& input_file,
                                                                          const std::vector<fs::path>& module_paths,
                                                                          const cactus::ProgramNode& root_prog,
                                                                          cactus::DecoratedProgram& decorated) {
    auto merged_codegen_prog      = std::make_unique<cactus::ProgramNode>();
    merged_codegen_prog->location = root_prog.location;

    // Build directory: sibling of input file, named "build"
    fs::path build_dir = fs::path(input_file).parent_path() / "build";
    {
        std::error_code ec;
        fs::create_directories(build_dir, ec);
        if (ec) {
            std::cerr << "error: cannot create build directory '" << build_dir.string() << "': " << ec.message()
                      << "\n";
            return {};
        }
    }

    // Prepend stdlib to module search paths (task 9.2)
    std::vector<fs::path> all_search_paths;
#ifdef CACTUS_STDLIB_DIR
    all_search_paths.emplace_back(CACTUS_STDLIB_DIR);
#endif
    all_search_paths.insert(all_search_paths.end(), module_paths.begin(), module_paths.end());

    // Resolve modules in dependency order (leaves first)
    cactus::ErrorReporter resolve_errors;
    cactus::ModuleResolver resolver(resolve_errors);
    auto modules = resolver.resolve(input_file, all_search_paths);
    print_errors(resolve_errors);
    if (resolve_errors.has_errors()) {
        return {};
    }

    // Compile each module in topo order
    std::unordered_map<std::string, cactus::DecoratedProgram> compiled;
    std::vector<fs::path> artifact_paths;

    // std.core lifecycle events are implicitly in scope for every module.
    // Compile and link it up-front when available so semantic analysis and
    // downstream codegen both see the authoritative declarations.
    if (!compile_implicit_std_core(build_dir, all_search_paths, compiled, artifact_paths, *merged_codegen_prog)) {
        return {};
    }

    for (auto& mod : modules) {
        if (compiled.contains(mod.qualified_name)) {
            // std.core may appear here from an explicit `use std.core` even
            // though it was already precompiled for lifecycle events.
            // Keep the preloaded artifact as the single source of symbols.
            continue;
        }
        if (!compile_module(mod, build_dir, compiled, artifact_paths, *merged_codegen_prog)) {
            return {};
        }
    }

    // Link all compiled modules
    cactus::ErrorReporter link_errors;
    cactus::ProgramLinker linker(link_errors);
    auto merged = linker.link(artifact_paths, merged_codegen_prog.get());
    print_errors(link_errors);
    if (!merged || link_errors.has_errors()) {
        return {};
    }
    decorated = std::move(*merged);
    // The linker produces an empty module_name; restore it from the root
    // module declaration so codegen can emit correctly-namespaced identifiers.
    for (const auto& decl : root_prog.declarations) {
        if (const auto* mod = std::get_if<cactus::ModuleNode>(&decl)) {
            decorated.module_name = mod->name;
            break;
        }
    }
    return merged_codegen_prog;
}

// The switches the backend's pass plans read; set before the reports, which print those plans.
static void apply_index_options(const CliArgs& args, cactus::DecoratedProgram& decorated) {
    decorated.index_pair_joins    = !args.no_indexed_joins;
    decorated.force_hashed_keys   = args.force_hashed_keys;
    decorated.share_static_stores = !args.no_shared_stores;
    decorated.grid_cell_size      = args.grid_cell_size;
}

static void apply_codegen_options(const CliArgs& args, cactus::DecoratedProgram& decorated) {
    if (args.force_row_stage) {
        for (auto& handler : decorated.execution_graph.handlers) {
            handler.contract.staging = {};
        }
    }
    decorated.retain_all_construction = args.retain_all_construction;
    decorated.contract_audit          = args.contract_audit;
    decorated.trace_rules             = args.trace_rules;
    decorated.always_sort_rows        = args.always_sort_rows;
    if (args.parallel_handlers) {
        decorated.parallel_handlers = cactus::plan_parallel_handlers(decorated);
    }
}

// Plans every pass and prints the plans' advice; false when a pass cannot be planned.
static bool plan_passes(const cactus::DecoratedProgram& decorated, cactus::PlannedPasses& planned) {
    try {
        planned = cactus::CppEnttCodegen::plan(decorated);
    } catch (const cactus::CodegenError& e) {
        std::cerr << e.location() << ": error: " << e.what() << "\n";
        return false;
    }
    for (const auto& advice : planned.advice) {
        std::cerr << advice.location.filename << ":" << advice.location.line << ":" << advice.location.column
                  << ": info: " << advice.message << "\n";
    }
    return true;
}

// Prints what --explain-rule or --report-cost asks for; an exit code when main() stops there.
static std::optional<int> print_reports(const CliArgs& args,
                                        const cactus::DecoratedProgram& decorated,
                                        const cactus::PassMethods& methods) {
    if (args.explain_rule.has_value()) {
        const auto explanation = cactus::explain_rule(decorated, *args.explain_rule, methods);
        if (!explanation.has_value()) {
            std::cerr << "error: " << explanation.error() << "\n";
            return 1;
        }
        std::cout << *explanation;
        return 0;
    }
    if (args.report_cost) {
        std::cout << cactus::cost_report(decorated, methods);
    }
    return std::nullopt;
}

static bool generate_cpp(const cactus::DecoratedProgram& decorated, std::string& generated) {
    try {
        generated = cactus::CppEnttCodegen::generate(decorated);
    } catch (const cactus::CodegenError& e) {
        std::cerr << e.location() << ": error: " << e.what() << "\n";
        return false;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return false;
    }

    return true;
}

static bool write_generated_output(const std::string& generated,
                                   const std::string& output_file,
                                   const std::string& backend) {
    if (output_file.empty()) {
        std::cout << generated;
    } else {
        std::ofstream ofs(output_file);
        if (!ofs.is_open()) {
            std::cerr << "error: cannot open output file '" << output_file << "'\n";
            return false;
        }
        ofs << generated;
        ofs.close();

#ifdef CACTUS_CLANG_FORMAT_EXE_PATH
        if (std::strlen(CACTUS_CLANG_FORMAT_EXE_PATH) > 0) {
            std::string clang_format_path;
            if (!clang_format_path.empty() && clang_format_path.front() == '"' && clang_format_path.back() == '"') {
                clang_format_path = clang_format_path.substr(1, clang_format_path.size() - 2);
            }

            const std::string format_command = std::string{"\""} + clang_format_path + "\" -i \"" + output_file + "\"";
            // NOLINTNEXTLINE(bugprone-command-processor)
            (void)std::system(format_command.c_str());
        }
#endif

        std::cerr << "Generated " << output_file << " (" << backend << " backend)\n";
    }
    return true;
}

// ── Main ─────────────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) try {
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }

    CliArgs args;
    if (auto exit_code = parse_cli_args(argc, argv, args); exit_code.has_value()) {
        return *exit_code;
    }
    const std::string& input_file             = args.input_file;
    std::string backend                       = args.backend;
    const std::string& output_file            = args.output_file;
    const std::vector<fs::path>& module_paths = args.module_paths;

    // ── Lex + parse root file ─────────────────────────────────────────────────
    cactus::ErrorReporter errors;
    auto root_prog = lex_and_parse(input_file, errors);
    if (!root_prog || errors.has_errors()) {
        print_errors(errors);
        return 1;
    }
    if (!validate_root_module_declaration(input_file, *root_prog, errors) || errors.has_errors()) {
        print_errors(errors);
        return 1;
    }

    cactus::DecoratedProgram decorated;
    std::unique_ptr<cactus::ProgramNode> merged_codegen_prog;
    if (has_use_declarations(*root_prog)) {
        merged_codegen_prog = compile_multi_module_pipeline(input_file, module_paths, *root_prog, decorated);
        if (!merged_codegen_prog) {
            return 1;
        }
    } else {
        cactus::SemanticAnalyzer analyzer(errors);
        decorated     = analyzer.analyze(*root_prog);
        decorated.ast = root_prog.get();
        if (!errors.has_errors()) {
            cactus::run_whole_program_passes(decorated, errors);
        }
        print_errors(errors);
        if (errors.has_errors()) {
            return 1;
        }
    }
    if (const auto warnings = printed_warnings(); args.warnings_as_errors && warnings > 0) {
        std::cerr << "error: " << warnings << (warnings == 1 ? " warning" : " warnings") << " treated as an error\n";
        return 1;
    }
    decorated.ast = merged_codegen_prog ? merged_codegen_prog.get() : root_prog.get();
    // A trace lists every projector's rows, and an audit checks each handler's own accesses.
    if (args.trace_rules || args.contract_audit || args.no_projection_fusion) {
        decorated.fusable.clear();
    }
    apply_index_options(args, decorated);
    cactus::PlannedPasses planned;
    if (!plan_passes(decorated, planned)) {
        return 1;
    }
    if (const auto exit_code = print_reports(args, decorated, planned.methods); exit_code.has_value()) {
        return *exit_code;
    }
    apply_codegen_options(args, decorated);
    std::string generated;
    if (!generate_cpp(decorated, generated) || !write_generated_output(generated, output_file, backend)) {
        return 1;
    }

    return 0;
} catch (...) {
    std::terminate();
}
