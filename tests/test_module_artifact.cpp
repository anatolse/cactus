// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity,bugprone-unchecked-optional-access)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "common/error_reporter.hpp"
#include "common/template_metadata.hpp"
#include "common/types.hpp"
#include "frontend/lexer.hpp"
#include "frontend/module_artifact.hpp"
#include "frontend/parser.hpp"
#include "frontend/program_linker.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>

using namespace cactus;
namespace fs = std::filesystem;

// ── Helpers ─────────────────────────────────────────────────────────────────

static fs::path test_build_dir() {
    return fs::path(CACTUS_TEST_FIXTURES_DIR) / "artifact_test_build";
}

static DecoratedProgram make_test_program() {
    DecoratedProgram prog;

    // Trait: Position (pub)
    ResolvedTrait pos;
    pos.name   = "Position";
    pos.is_pub = true;
    ResolvedField fx;
    fx.name       = "x";
    fx.type       = make_float_type();
    fx.is_var     = true;
    fx.is_persist = true;
    ResolvedField fy;
    fy.name                 = "y";
    fy.type                 = make_float_type();
    fy.is_var               = true;
    pos.fields              = {fx, fy};
    prog.traits["Position"] = pos;

    // Trait: PlayerPhysics (non-pub)
    ResolvedTrait phys;
    phys.name   = "PlayerPhysics";
    phys.is_pub = false;
    ResolvedField fmass;
    fmass.name                   = "mass";
    fmass.type                   = make_float_type();
    fmass.is_var                 = true;
    phys.fields                  = {fmass};
    prog.traits["PlayerPhysics"] = phys;

    // Enum: Direction
    ResolvedEnum dir;
    dir.name                = "Direction";
    dir.variants            = {"Up", "Down", "Left", "Right"};
    prog.enums["Direction"] = dir;

    // Rule dependency
    RuleDependency dep;
    dep.rule_name = "MoveSystem";
    dep.reads     = {"Position"};
    dep.writes    = {"Position"};
    dep.emits     = {};
    prog.dependency_graph.push_back(dep);

    prog.ast = nullptr;
    return prog;
}

static SymbolId test_symbol(SymbolKind kind, const std::string& local_name) {
    return make_symbol_id(kind, "runtime.lib", local_name);
}

// ── Artifact filename ────────────────────────────────────────────────────────

// Instantiates `Item(a = 4)` under the given qualifier against the supplied view
// of module `library`, and hands back the flattened creation plan the consumer
// ended up with. An aliased import is addressable by the alias or by the
// canonical module path, so both spellings have to reach the same signature.
static EntityNode instantiate_imported_item(ImportedSymbols symbols,
                                            ErrorReporter& errors,
                                            const std::string& qualifier = "lib") {
    ModuleImports imports;
    imports.add("lib", std::move(symbols));
    Lexer lexer("module consumer\n"
                "use library as lib\n"
                "entity First from " +
                    qualifier + ".Item(a = 4)\n",
                "consumer.cactus",
                errors);
    Parser parser(lexer.tokenize(), errors);
    auto ast = parser.parse_program();
    SemanticAnalyzer analyzer(errors);
    analyzer.analyze(ast, imports);
    return std::move(std::get<EntityNode>(ast.declarations.back()));
}

TEST_CASE("ModuleArtifact: imported template defaults retain typed bindings", "[artifact][template-parameters]") {
    ErrorReporter errors;
    Lexer lexer(R"(module library
pub trait Data:
    var value: int
pub template Item(a: int, b: int = a * 2):
    Data:
        value = b
)",
                "library.cactus",
                errors);
    Parser parser(lexer.tokenize(), errors);
    auto ast = parser.parse_program();
    SemanticAnalyzer analyzer(errors);
    auto program = analyzer.analyze(ast);
    REQUIRE_FALSE(errors.has_errors());

    ImportedSymbols source_symbols;
    source_symbols.module_name    = "library";
    source_symbols.traits["Data"] = program.traits.at("Data");
    source_symbols.templates["Item"] = exported_template(program, "library", "Item");
    const auto from_source           = instantiate_imported_item(std::move(source_symbols), errors);
    REQUIRE_FALSE(errors.has_errors());

    ModuleArtifact artifact(errors);
    const auto directory = test_build_dir();
    REQUIRE(artifact.save(program, "library", directory));
    auto symbols = artifact.extract_pub_symbols(directory / "library.cmod");
    REQUIRE(symbols.has_value());
    const auto from_artifact = instantiate_imported_item(std::move(*symbols), errors);
    REQUIRE_FALSE(errors.has_errors());

    REQUIRE(from_artifact.initializers.size() == 2);
    REQUIRE(from_artifact.traits.size() == 1);
    CHECK(from_artifact.initializers[0].index == 0);
    CHECK(from_artifact.initializers[1].index == 1);
    CHECK(from_artifact.initializers[1].type.kind == TypeKind::Int);
    CHECK(from_artifact.traits[0].resolved_trait_id == make_symbol_id(SymbolKind::Trait, "library", "Data"));
    // The default `b = a * 2` crosses the artifact as an expression, so the
    // dependent slot reference has to survive serialization, not just the type.
    const auto& product = std::get<BinaryExpr>(from_artifact.initializers[1].value->expr);
    CHECK(product.op == "*");
    CHECK(std::get<IdentExpr>(product.left->expr).template_slot == 0);

    REQUIRE(from_source.initializers.size() == from_artifact.initializers.size());
    for (std::size_t i = 0; i < from_source.initializers.size(); ++i) {
        CHECK(from_source.initializers[i].index == from_artifact.initializers[i].index);
        CHECK(from_source.initializers[i].type.kind == from_artifact.initializers[i].type.kind);
    }
    REQUIRE(from_source.traits.size() == from_artifact.traits.size());
    CHECK(from_source.traits[0].resolved_trait_id == from_artifact.traits[0].resolved_trait_id);
    CHECK(from_source.traits[0].assignments.size() == from_artifact.traits[0].assignments.size());

    auto canonical_symbols = artifact.extract_pub_symbols(directory / "library.cmod");
    REQUIRE(canonical_symbols.has_value());
    const auto from_canonical = instantiate_imported_item(std::move(*canonical_symbols), errors, "library");
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(from_canonical.initializers.size() == from_artifact.initializers.size());
    for (std::size_t i = 0; i < from_canonical.initializers.size(); ++i) {
        CHECK(from_canonical.initializers[i].index == from_artifact.initializers[i].index);
    }
}

TEST_CASE("ModuleArtifact: artifact_filename simple", "[artifact]") {
    auto p = ModuleArtifact::artifact_filename("player");
    CHECK(p.string() == "player.cmod");
}

TEST_CASE("ModuleArtifact: artifact_filename dotted", "[artifact]") {
    auto p = ModuleArtifact::artifact_filename("enemies.walker");
    CHECK(p.string() == "enemies.walker.cmod");
}

// ── Round-trip ───────────────────────────────────────────────────────────────

TEST_CASE("ModuleArtifact: round-trip save and load", "[artifact]") {
    auto build_dir = test_build_dir();
    // Clean up first
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    auto program = make_test_program();

    // Save
    bool saved = artifact.save(program, "player", build_dir);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(saved);

    auto artifact_path = build_dir / "player.cmod";
    CHECK(fs::exists(artifact_path));

    // Load
    std::string loaded_name;
    auto loaded = artifact.load(artifact_path, loaded_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());

    CHECK(loaded_name == "player");
    CHECK(loaded->traits.size() == 2);
    CHECK(loaded->enums.size() == 1);
    CHECK(loaded->dependency_graph.size() == 1);
    CHECK(loaded->ast == nullptr);

    // Verify trait data
    REQUIRE(loaded->traits.count("Position") == 1);
    auto& pos = loaded->traits.at("Position");
    CHECK(pos.is_pub);
    REQUIRE(pos.fields.size() == 2);
    CHECK(pos.fields[0].name == "x");
    CHECK(pos.fields[0].is_var);
    CHECK(pos.fields[0].is_persist);
    CHECK(pos.fields[0].type.kind == TypeKind::Float);

    // Verify non-pub trait
    REQUIRE(loaded->traits.count("PlayerPhysics") == 1);
    CHECK_FALSE(loaded->traits.at("PlayerPhysics").is_pub);

    // Verify enum
    REQUIRE(loaded->enums.count("Direction") == 1);
    CHECK(loaded->enums.at("Direction").variants.size() == 4);

    // Verify dep graph
    CHECK(loaded->dependency_graph[0].rule_name == "MoveSystem");
    CHECK(loaded->dependency_graph[0].reads.count("Position") == 1);

    // Clean up
    fs::remove_all(build_dir, ec);
}

// ── Pub symbol extraction ────────────────────────────────────────────────────

TEST_CASE("ModuleArtifact: extract_pub_symbols only returns pub traits", "[artifact]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    auto program = make_test_program();

    artifact.save(program, "player", build_dir);
    REQUIRE_FALSE(errors.has_errors());

    auto path    = build_dir / "player.cmod";
    auto symbols = artifact.extract_pub_symbols(path);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(symbols.has_value());

    CHECK(symbols->module_name == "player");
    // Only pub trait "Position" should be extracted
    CHECK(symbols->traits.size() == 1);
    REQUIRE(symbols->traits.contains("Position"));
    CHECK_FALSE(symbols->traits.contains("PlayerPhysics"));

    // Enum should be present
    CHECK(symbols->enums.size() == 1);

    fs::remove_all(build_dir, ec);
}

// ── Build directory creation ─────────────────────────────────────────────────

TEST_CASE("ModuleArtifact: creates build directory if missing", "[artifact]") {
    auto build_dir = test_build_dir() / "new_subdir";
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    REQUIRE_FALSE(fs::exists(build_dir));

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    auto program = make_test_program();

    bool saved = artifact.save(program, "test_module", build_dir);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(saved);
    CHECK(fs::exists(build_dir));
    CHECK(fs::exists(build_dir / "test_module.cmod"));

    fs::remove_all(test_build_dir(), ec);
}

// ── Overwrite existing artifact ──────────────────────────────────────────────

TEST_CASE("ModuleArtifact: overwrites existing artifact", "[artifact]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    auto program = make_test_program();

    // Save once
    artifact.save(program, "player", build_dir);
    auto path  = build_dir / "player.cmod";
    auto size1 = fs::file_size(path);

    // Add another trait and save again
    ResolvedTrait extra;
    extra.name              = "Extra";
    extra.is_pub            = true;
    program.traits["Extra"] = extra;

    artifact.save(program, "player", build_dir);
    REQUIRE_FALSE(errors.has_errors());

    // File should exist and be different (larger)
    CHECK(fs::exists(path));
    auto size2 = fs::file_size(path);
    CHECK(size2 > size1);

    // Load and verify
    std::string name;
    auto loaded = artifact.load(path, name);
    REQUIRE(loaded.has_value());
    CHECK(loaded->traits.size() == 3);  // Position + PlayerPhysics + Extra

    fs::remove_all(build_dir, ec);
}

// ── Version mismatch ─────────────────────────────────────────────────────────

TEST_CASE("ModuleArtifact: version mismatch error", "[artifact]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    fs::create_directories(build_dir);

    // Write a file with wrong version manually
    auto path = build_dir / "stale.cmod";
    {
        std::ofstream out(path, std::ios::binary);
        out.write("CMOD", 4);
        const char bad_version = 99;
        out.write(&bad_version, 1);
        // rest is garbage
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    std::string name;
    auto result = artifact.load(path, name);
    CHECK_FALSE(result.has_value());
    CHECK(errors.has_errors());

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: pre-rename version 9 artifact rejected cleanly", "[artifact]") {
    // Version 9 is the last format version before the system->rule rename bumped
    // CURRENT_VERSION to 10 (SystemDependency -> RuleDependency). A `.cmod` produced
    // by that older compiler must be rejected with the version-mismatch diagnostic
    // rather than crashing or silently misreading the renamed section as the old shape.
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    fs::create_directories(build_dir);

    auto path = build_dir / "pre-rename.cmod";
    {
        std::ofstream out(path, std::ios::binary);
        out.write("CMOD", 4);
        const char old_version = 9;
        out.write(&old_version, 1);
        // rest is garbage in the old (SystemDependency) shape; the version check
        // must reject before any of it is interpreted.
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    std::string name;
    auto result = artifact.load(path, name);
    CHECK_FALSE(result.has_value());
    CHECK(errors.has_errors());

    fs::remove_all(build_dir, ec);
}

// ── Funcs round-trip (task 5.7) ─────────────────────────────────────────────

TEST_CASE("ModuleArtifact: extern func round-trips through save/load", "[artifact][extern-func]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    DecoratedProgram prog = make_test_program();

    // Add an extern func
    ResolvedFunc lerp;
    lerp.name      = "lerp";
    lerp.is_pub    = true;
    lerp.is_extern = true;
    ResolvedParam pa;
    pa.name = "a";
    pa.type = make_float_type();
    lerp.params.push_back(pa);
    ResolvedParam pb;
    pb.name = "b";
    pb.type = make_float_type();
    lerp.params.push_back(pb);
    ResolvedParam pt;
    pt.name = "t";
    pt.type = make_float_type();
    lerp.params.push_back(pt);
    lerp.return_type   = make_float_type();
    prog.funcs["lerp"] = lerp;

    // Also add a non-pub func
    ResolvedFunc helper;
    helper.name                   = "internal_helper";
    helper.is_pub                 = false;
    helper.is_extern              = true;
    prog.funcs["internal_helper"] = helper;

    artifact.save(prog, "mathlib", build_dir);
    REQUIRE_FALSE(errors.has_errors());

    auto path = build_dir / "mathlib.cmod";
    std::string name;
    auto loaded = artifact.load(path, name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());

    CHECK(name == "mathlib");
    REQUIRE(loaded->funcs.contains("lerp"));
    auto& lf = loaded->funcs.at("lerp");
    CHECK(lf.name == "lerp");
    CHECK(lf.is_pub);
    CHECK(lf.is_extern);
    REQUIRE(lf.params.size() == 3);
    CHECK(lf.params[0].name == "a");
    CHECK(lf.params[0].type.kind == TypeKind::Float);
    REQUIRE(lf.return_type.has_value());
    CHECK(lf.return_type->kind == TypeKind::Float);

    // Non-pub func also round-trips
    REQUIRE(loaded->funcs.contains("internal_helper"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: whether a stage can call a func, and why not, round-trips",
          "[artifact][stage-functions]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    DecoratedProgram prog = make_test_program();
    ResolvedFunc doubled;
    doubled.name               = "doubled";
    doubled.is_pub             = true;
    doubled.stage_translatable = true;
    doubled.return_type        = make_float_type();
    prog.funcs["doubled"]      = doubled;
    ResolvedFunc looped;
    looped.name          = "looped";
    looped.is_pub        = true;
    looped.stage_blocker = "'shapes.looped' loops over a range whose bound is not constant";
    looped.return_type   = make_float_type();
    looped.fragment_only_call = "sample";
    prog.funcs["looped"] = looped;

    REQUIRE(artifact.save(prog, "shapes", build_dir));
    std::string name;
    auto loaded = artifact.load(build_dir / "shapes.cmod", name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    CHECK(loaded->funcs.at("doubled").stage_translatable);
    CHECK(loaded->funcs.at("doubled").stage_blocker.empty());
    CHECK_FALSE(loaded->funcs.at("looped").stage_translatable);
    CHECK(loaded->funcs.at("looped").stage_blocker == looped.stage_blocker);
    CHECK(loaded->funcs.at("doubled").fragment_only_call.empty());
    CHECK(loaded->funcs.at("looped").fragment_only_call == "sample");

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: extract_pub_symbols returns pub extern funcs only", "[artifact][extern-func]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    DecoratedProgram prog = make_test_program();

    // Add pub extern func
    ResolvedFunc pub_func;
    pub_func.name      = "lerp";
    pub_func.is_pub    = true;
    pub_func.is_extern = true;
    prog.funcs["lerp"] = pub_func;

    // Add non-pub extern func
    ResolvedFunc priv_func;
    priv_func.name         = "internal";
    priv_func.is_pub       = false;
    priv_func.is_extern    = true;
    prog.funcs["internal"] = priv_func;

    artifact.save(prog, "testmod", build_dir);
    REQUIRE_FALSE(errors.has_errors());

    auto path    = build_dir / "testmod.cmod";
    auto symbols = artifact.extract_pub_symbols(path);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(symbols.has_value());

    // Only pub func should be in symbols
    CHECK(symbols->funcs.size() == 1);
    REQUIRE(symbols->funcs.contains("lerp"));
    CHECK_FALSE(symbols->funcs.contains("internal"));
    CHECK(symbols->funcs.at("lerp").is_pub);
    CHECK(symbols->funcs.at("lerp").is_extern);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: stdlib physics query API symbols round-trip", "[artifact][extern-func][stdlib][physics]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    DecoratedProgram prog;

    ResolvedEnum kind;
    kind.name             = "QueryResultKind";
    kind.variants         = {"Empty", "Hit"};
    prog.enums[kind.name] = kind;

    ResolvedStruct contact;
    contact.name               = "QueryContact2D";
    contact.fields             = {{.name = "other", .type = make_entity_id_type()},
                                  {.name = "normal", .type = make_vec2_type()},
                                  {.name = "distance", .type = make_float_type()},
                                  {.name = "overlap", .type = make_vec2_type()}};
    prog.structs[contact.name] = contact;

    ResolvedStruct query_result;
    query_result.name   = "QueryResult2D";
    query_result.fields = {{.name = "kind", .type = {.kind = TypeKind::Enum, .name = "QueryResultKind"}},
                           {.name = "contact", .type = {.kind = TypeKind::Struct, .name = "QueryContact2D"}}};
    prog.structs[query_result.name] = query_result;

    ResolvedFunc cast;
    cast.name             = "query_cast_nearest";
    cast.is_pub           = true;
    cast.is_extern        = true;
    cast.return_type      = TypeInfo{.kind = TypeKind::Struct, .name = "QueryResult2D"};
    cast.params           = {{.name = "subject", .type = make_entity_id_type()},
                             {.name = "delta", .type = make_vec2_type()},
                             {.name = "mask", .type = make_int_type()},
                             {.name = "exclude", .type = make_entity_id_type()}};
    prog.funcs[cast.name] = cast;

    ResolvedFunc overlap_all;
    overlap_all.name             = "query_overlap_all";
    overlap_all.is_pub           = true;
    overlap_all.is_extern        = true;
    overlap_all.return_type      = make_list_type(TypeInfo{.kind = TypeKind::Struct, .name = "QueryContact2D"});
    overlap_all.params           = {{.name = "subject", .type = make_entity_id_type()},
                                    {.name = "mask", .type = make_int_type()},
                                    {.name = "exclude", .type = make_entity_id_type()}};
    prog.funcs[overlap_all.name] = overlap_all;

    REQUIRE(artifact.save(prog, "std.physics.flat", build_dir));
    REQUIRE_FALSE(errors.has_errors());

    std::string loaded_name;
    auto loaded = artifact.load(build_dir / "std.physics.flat.cmod", loaded_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    CHECK(loaded_name == "std.physics.flat");

    REQUIRE(loaded->enums.contains("QueryResultKind"));
    CHECK(loaded->enums.at("QueryResultKind").variants == std::vector<std::string>{"Empty", "Hit"});
    REQUIRE(loaded->structs.contains("QueryContact2D"));
    REQUIRE(loaded->structs.contains("QueryResult2D"));
    REQUIRE(loaded->funcs.contains("query_cast_nearest"));
    CHECK(loaded->funcs.at("query_cast_nearest").return_type->name == "QueryResult2D");
    REQUIRE(loaded->funcs.contains("query_overlap_all"));
    REQUIRE(loaded->funcs.at("query_overlap_all").return_type.has_value());
    CHECK(loaded->funcs.at("query_overlap_all").return_type->kind == TypeKind::List);
    REQUIRE(loaded->funcs.at("query_overlap_all").return_type->element != nullptr);
    CHECK(loaded->funcs.at("query_overlap_all").return_type->element->name == "QueryContact2D");

    auto symbols = artifact.extract_pub_symbols(build_dir / "std.physics.flat.cmod");
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(symbols.has_value());
    CHECK(symbols->funcs.contains("query_cast_nearest"));
    CHECK(symbols->funcs.contains("query_overlap_all"));
    CHECK(symbols->structs.contains("QueryContact2D"));
    CHECK(symbols->structs.contains("QueryResult2D"));
    CHECK(symbols->enums.contains("QueryResultKind"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: version-1 artifact rejected with error", "[artifact][extern-func]") {
    // This is covered by the existing "version mismatch error" test (version 99)
    // which also rejects version 1 (since CURRENT_VERSION is now 2)
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    fs::create_directories(build_dir);

    // Write a file with version 1 (old format, no funcs section)
    auto path = build_dir / "v1.cmod";
    {
        std::ofstream out(path, std::ios::binary);
        out.write("CMOD", 4);
        const char v1 = 1;
        out.write(&v1, 1);
        // rest doesn't matter
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    std::string name;
    auto result = artifact.load(path, name);
    CHECK_FALSE(result.has_value());
    CHECK(errors.has_errors());  // version 1 != CURRENT_VERSION(2) → error

    fs::remove_all(build_dir, ec);
}

// ── Task 4.6: Canonical identity round-trip ───────────────────────────────────

TEST_CASE("ModuleArtifact: canonical identity round-trips through save/load", "[artifact][4.6]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    DecoratedProgram prog;

    // Trait with pre-set canonical identity (as set by semantic analysis).
    ResolvedTrait wt;
    wt.name                       = "WorldTransform";
    wt.is_pub                     = true;
    wt.module_name                = "std.transform.flat";
    wt.canonical_id               = "std.transform.flat.WorldTransform";
    prog.traits["WorldTransform"] = wt;

    // Func with pre-set canonical identity.
    ResolvedFunc wp;
    wp.name                      = "world_position";
    wp.is_pub                    = true;
    wp.is_extern                 = true;
    wp.module_name               = "std.transform.flat";
    wp.canonical_id              = "std.transform.flat.world_position";
    prog.funcs["world_position"] = wp;

    REQUIRE(artifact.save(prog, "std.transform.flat", build_dir));
    REQUIRE_FALSE(errors.has_errors());

    std::string loaded_name;
    auto loaded = artifact.load(build_dir / "std.transform.flat.cmod", loaded_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    CHECK(loaded_name == "std.transform.flat");

    REQUIRE(loaded->traits.count("WorldTransform") == 1);
    const auto& lt = loaded->traits.at("WorldTransform");
    CHECK(lt.canonical_id == "std.transform.flat.WorldTransform");
    CHECK(lt.module_name == "std.transform.flat");

    REQUIRE(loaded->funcs.count("world_position") == 1);
    const auto& lf = loaded->funcs.at("world_position");
    CHECK(lf.canonical_id == "std.transform.flat.world_position");
    CHECK(lf.module_name == "std.transform.flat");

    // extract_pub_symbols also preserves canonical identity
    auto syms = artifact.extract_pub_symbols(build_dir / "std.transform.flat.cmod");
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(syms.has_value());
    CHECK(syms->traits.at("WorldTransform").canonical_id == "std.transform.flat.WorldTransform");
    CHECK(syms->funcs.at("world_position").canonical_id == "std.transform.flat.world_position");

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: canonical identity preserved as-is (not derived) when not set", "[artifact][4.6]") {
    // Traits/structs/enums with empty canonical_id are serialised with an empty canonical_id.
    // The linker is responsible for deriving canonical identity from src_module_name at merge time.
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    auto prog = make_test_program();  // traits have empty canonical_id

    REQUIRE(artifact.save(prog, "physics", build_dir));
    REQUIRE_FALSE(errors.has_errors());

    std::string loaded_name;
    auto loaded = artifact.load(build_dir / "physics.cmod", loaded_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());

    REQUIRE(loaded->traits.count("Position") == 1);
    CHECK(loaded->traits.at("Position").canonical_id.empty());  // not derived by serializer
    CHECK(loaded->traits.at("Position").module_name == "physics");

    REQUIRE(loaded->enums.count("Direction") == 1);
    CHECK(loaded->enums.at("Direction").canonical_id.empty());  // not derived by serializer

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: dep_graph after_rules round-trips through save/load", "[artifact][4.6]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    DecoratedProgram prog;

    RuleDependency dep;
    dep.rule_name = "Follow2D";
    dep.reads.insert("std.transform.flat.WorldTransform");
    dep.after_rules = {"std.transform.flat.TransformPropagation"};
    prog.dependency_graph.push_back(dep);

    REQUIRE(artifact.save(prog, "game", build_dir));
    REQUIRE_FALSE(errors.has_errors());

    std::string loaded_name;
    auto loaded = artifact.load(build_dir / "game.cmod", loaded_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());

    REQUIRE(loaded->dependency_graph.size() == 1);
    const auto& d = loaded->dependency_graph[0];
    CHECK(d.rule_name == "Follow2D");
    CHECK(d.reads.count("std.transform.flat.WorldTransform") == 1);
    REQUIRE(d.after_rules.size() == 1);
    CHECK(d.after_rules[0] == "std.transform.flat.TransformPropagation");

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: runtime declarations and handler graph round-trip", "[artifact][runtime-graph][4.1]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto frame    = test_symbol(SymbolKind::Event, "frame");
    const auto tick     = test_symbol(SymbolKind::Phase, "tick");
    const auto position = test_symbol(SymbolKind::Trait, "Position");
    const auto layout   = test_symbol(SymbolKind::Trait, "ComputedLayout");
    const auto spawned  = test_symbol(SymbolKind::Event, "Spawned");
    const auto tmpl     = test_symbol(SymbolKind::Template, "Actor");
    const auto first    = test_symbol(SymbolKind::Rule, "First");
    const auto second   = test_symbol(SymbolKind::Rule, "Second");
    const ResolvedHandlerTrigger tick_trigger{.kind = HandlerTriggerKind::Phase, .symbol = tick};
    const HandlerIdentity first_handler{.rule = first, .trigger = tick_trigger};
    const HandlerIdentity second_handler{.rule = second, .trigger = tick_trigger};

    DecoratedProgram prog;
    ResolvedEvent frame_decl;
    frame_decl.name         = "frame";
    frame_decl.module_name  = "runtime.lib";
    frame_decl.canonical_id = make_canonical_id(frame);
    frame_decl.symbol_id    = frame;
    frame_decl.is_pub       = true;
    frame_decl.is_external  = true;
    frame_decl.fields       = {{.name = "dt", .type = make_float_type(), .has_default = true}};
    prog.events.emplace(frame_decl.name, frame_decl);
    prog.pub_events.insert(frame_decl.name);

    ResolvedPhase tick_decl;
    tick_decl.name            = "tick";
    tick_decl.module_name     = "runtime.lib";
    tick_decl.canonical_id    = make_canonical_id(tick);
    tick_decl.symbol_id       = tick;
    tick_decl.is_pub          = true;
    tick_decl.has_every       = true;
    tick_decl.has_max         = true;
    tick_decl.from_sources    = {{.kind = HandlerTriggerKind::Event, .symbol = frame}};
    tick_decl.runtime_root    = frame;
    tick_decl.every_seconds   = 0.02;
    tick_decl.max_repetitions = 4;
    const PhaseRate tick_rate{.entity = make_symbol_id(SymbolKind::Entity, "runtime.lib", "Clock"),
                              .trait  = make_symbol_id(SymbolKind::Trait, "runtime.lib", "Pace"),
                              .field  = "scale"};
    tick_decl.rate = tick_rate;
    tick_decl.fields          = {
        {.name = "dt", .type = make_float_type(), .is_synthesized = true},
        {.name = "alpha", .type = make_float_type(), .is_synthesized = true, .is_completion_only = true},
        {.name        = "frame_dt",
         .type        = make_float_type(),
         .has_default = true,
         .source_binding =
             PhaseFieldSource{.kind = PhaseFieldSource::Kind::RootEvent, .source = frame, .member = "dt"}}};
    prog.phases.emplace(tick_decl.name, tick_decl);

    HandlerContract contract;
    contract.selection   = {position};
    contract.domain_kind = HandlerDomainKind::Unary;
    contract.reads       = {position};
    contract.writes      = {position};
    contract.projects    = {layout};
    contract.observed_membership = {layout};
    contract.own_row_traits      = {position};
    contract.storage_writes      = {position};
    contract.emits       = {spawned};
    contract.commands    = {{.kind = HandlerCommandKind::Spawn, .target = tmpl}};
    contract.effects     = {"graphics"};
    InferredHandlerContract inferred;
    static_cast<HandlerContract&>(inferred) = contract;
    inferred.rule                           = second;
    inferred.trigger                        = tick_trigger;
    prog.handler_contracts.push_back(std::move(inferred));

    prog.execution_graph.phases.push_back(PhasePlan{.phase               = tick,
                                                    .source_dependencies = tick_decl.from_sources,
                                                    .fields              = tick_decl.fields,
                                                    .runtime_root        = frame,
                                                    .every_seconds       = 0.02,
                                                    .max_repetitions     = 4,
                                                    .rate                = tick_rate,
                                                    .declaration_order   = {.declaration_index = 1}});
    prog.execution_graph.handlers.push_back(HandlerNode{.identity          = first_handler,
                                                        .contract          = {},
                                                        .kept              = position,
                                                        .declaration_order = {.declaration_index = 2},
                                                        .location          = {"runtime.cactus", 10, 3}});
    prog.execution_graph.handlers.push_back(HandlerNode{.identity          = second_handler,
                                                        .implementation    = HandlerImplementationKind::External,
                                                        .contract          = contract,
                                                        .explicit_after    = {first_handler},
                                                        .declaration_order = {.declaration_index = 3},
                                                        .location          = {"runtime.cactus", 20, 5}});
    prog.execution_graph.drawing_rules.push_back(DrawingRulePlan{
        .rule = first_handler.rule, .vertex_handler = first_handler, .fragment_handler = second_handler});
    prog.execution_graph.schedule_edges.push_back(ScheduleEdge{.before            = first_handler,
                                                               .after             = second_handler,
                                                               .kind              = ScheduleEdgeKind::ExplicitHandler,
                                                               .orientation       = ScheduleEdgeOrientation::Explicit,
                                                               .trait_provenance  = {position},
                                                               .effect_provenance = {"graphics"}});
    prog.execution_graph.phase_barriers.push_back(
        PhaseBarrierEdge{.upstream_phase = tick, .downstream_handler = second_handler});
    prog.execution_graph.event_flows.push_back(
        EventFlowEdge{.producer = first_handler, .event = spawned, .consumer = second_handler, .delayed = true});
    prog.execution_graph.lifecycle_flows.push_back(LifecycleFlowEdge{
        .producer = second_handler, .trait = position, .added = false, .consumer = first_handler, .delayed = true});
    prog.execution_graph.activation_depths = {
        ActivationDepth{.kind = ActivationRootKind::Phase, .symbol = tick, .depth = 2, .produces_delays = true},
        ActivationDepth{.kind = ActivationRootKind::StartupArrival, .depth = 1}};
    prog.execution_graph.stable_topological_order = {first_handler, second_handler};
    prog.execution_graph.dependency_levels.push_back(
        DependencyLevel{.activation = tick_trigger, .index = 1, .handlers = {second_handler}});

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(prog, "runtime.lib", build_dir));
    std::string module_name;
    auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    CHECK(module_name == "runtime.lib");
    REQUIRE(loaded->events.contains("frame"));
    CHECK(loaded->events.at("frame").is_external);
    CHECK(loaded->events.at("frame").fields[0].has_default);
    REQUIRE(loaded->phases.contains("tick"));
    CHECK(loaded->phases.at("tick").every_seconds == 0.02);
    CHECK(loaded->phases.at("tick").max_repetitions == 4);
    CHECK(loaded->phases.at("tick").rate == tick_rate);
    CHECK(loaded->phases.at("tick").fields[1].is_completion_only);
    REQUIRE(loaded->phases.at("tick").fields[2].source_binding.has_value());
    CHECK(loaded->phases.at("tick").fields[2].source_binding->kind == PhaseFieldSource::Kind::RootEvent);
    CHECK(loaded->phases.at("tick").fields[2].source_binding->source == frame);
    CHECK(loaded->phases.at("tick").fields[2].source_binding->member == "dt");
    REQUIRE(loaded->handler_contracts.size() == 1);
    CHECK(loaded->handler_contracts[0].effects.contains("graphics"));
    CHECK(loaded->handler_contracts[0].commands == contract.commands);
    CHECK(loaded->handler_contracts[0].projects == std::unordered_set<SymbolId>{layout});
    CHECK(loaded->handler_contracts[0].observed_membership == std::unordered_set<SymbolId>{layout});
    CHECK(loaded->handler_contracts[0].own_row_traits == std::unordered_set<SymbolId>{position});
    CHECK(loaded->handler_contracts[0].storage_writes == std::unordered_set<SymbolId>{position});
    CHECK_FALSE(loaded->handler_contracts[0].writes.contains(layout));
    REQUIRE(loaded->execution_graph.phases.size() == 1);
    CHECK(loaded->execution_graph.phases[0].rate == tick_rate);
    REQUIRE(loaded->execution_graph.handlers.size() == 2);
    CHECK(loaded->execution_graph.handlers[1].identity == second_handler);
    CHECK(loaded->execution_graph.handlers[0].kept == position);
    CHECK_FALSE(loaded->execution_graph.handlers[1].kept.has_value());
    REQUIRE(loaded->execution_graph.drawing_rules.size() == 1);
    CHECK(loaded->execution_graph.drawing_rules[0].rule == first_handler.rule);
    CHECK(loaded->execution_graph.drawing_rules[0].vertex_handler == first_handler);
    CHECK(loaded->execution_graph.drawing_rules[0].fragment_handler == second_handler);
    CHECK(loaded->execution_graph.handlers[1].contract.projects == std::unordered_set<SymbolId>{layout});
    CHECK_FALSE(loaded->execution_graph.handlers[1].contract.writes.contains(layout));
    CHECK(loaded->execution_graph.handlers[1].explicit_after == std::vector<HandlerIdentity>{first_handler});
    CHECK(loaded->execution_graph.handlers[1].location == SourceLocation{"runtime.cactus", 20, 5});
    REQUIRE(loaded->execution_graph.schedule_edges.size() == 1);
    CHECK(loaded->execution_graph.schedule_edges[0].trait_provenance == std::vector<SymbolId>{position});
    CHECK(loaded->execution_graph.schedule_edges[0].effect_provenance == std::vector<std::string>{"graphics"});
    CHECK(loaded->execution_graph.phase_barriers.size() == 1);
    REQUIRE(loaded->execution_graph.event_flows.size() == 1);
    CHECK(loaded->execution_graph.event_flows[0].delayed);
    REQUIRE(loaded->execution_graph.lifecycle_flows.size() == 1);
    const auto& lifecycle = loaded->execution_graph.lifecycle_flows[0];
    CHECK(lifecycle.producer == second_handler);
    CHECK(lifecycle.trait == position);
    CHECK_FALSE(lifecycle.added);
    CHECK(lifecycle.consumer == first_handler);
    CHECK(lifecycle.delayed);
    CHECK(loaded->execution_graph.activation_depths == prog.execution_graph.activation_depths);
    CHECK(loaded->execution_graph.stable_topological_order ==
          std::vector<HandlerIdentity>{first_handler, second_handler});
    CHECK(loaded->execution_graph.dependency_levels[0].activation == tick_trigger);

    auto symbols = artifact.extract_pub_symbols(build_dir / "runtime.lib.cmod");
    REQUIRE(symbols.has_value());
    REQUIRE(symbols->event_symbols.contains("frame"));
    CHECK(symbols->event_symbols.at("frame").is_external);
    CHECK(symbols->event_symbols.at("frame").symbol_id == frame);
    REQUIRE(symbols->phase_symbols.contains("tick"));
    CHECK(symbols->phase_symbols.at("tick").runtime_root == frame);
    CHECK(symbols->phase_symbols.at("tick").fields[1].is_completion_only);
    REQUIRE(symbols->phase_symbols.at("tick").fields[2].source_binding.has_value());
    CHECK(symbols->phase_symbols.at("tick").fields[2].source_binding->kind == PhaseFieldSource::Kind::RootEvent);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: artifact from before shape-generic spatial plans is rejected", "[artifact][spatial-join]") {
    CHECK(ModuleArtifact::CURRENT_VERSION == 77);
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    fs::create_directories(build_dir);

    auto path = build_dir / "sphere-plan.cmod";
    {
        std::ofstream out(path, std::ios::binary);
        out.write("CMOD", 4);
        const char previous_version = 22;
        out.write(&previous_version, 1);
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    std::string name;
    CHECK_FALSE(artifact.load(path, name).has_value());
    REQUIRE(errors.has_errors());
    CHECK(errors.diagnostics()[0].message.contains("incompatible module artifact version"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: a shape-generic spatial join plan round-trips", "[artifact][spatial-join]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto tick = test_symbol(SymbolKind::Event, "tick");
    const auto rule = test_symbol(SymbolKind::Rule, "Detect");
    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Event, .symbol = tick};

    const SpatialJoinPlan plan{
        .dimension = SpatialJoinDimension::Volume3D,
        .left      = SpatialShape{.binding_index = 1, .kind = SpatialShapeKind::Sphere, .slots = {{0}, {1}}},
        .right     = SpatialShape{.binding_index = 0, .kind = SpatialShapeKind::Box, .slots = {{2}, {3, 0, 1}, {4}}},
        .matched_predicate_index = 2};
    InferredHandlerContract inferred;
    inferred.rule         = rule;
    inferred.trigger      = trigger;
    inferred.domain_kind  = HandlerDomainKind::Pair;
    inferred.spatial_join = plan;

    DecoratedProgram program;
    program.handler_contracts.push_back(inferred);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);

    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->handler_contracts.size() == 1);
    REQUIRE(loaded->handler_contracts.front().spatial_join.has_value());
    CHECK(*loaded->handler_contracts.front().spatial_join == plan);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: an equality join plan round-trips", "[artifact][equality-join]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Event, .symbol = test_symbol(SymbolKind::Event, "tick")};
    const EqualityJoinPlan plan{.lookup_sides = {0, 1},
                                .keys = {EqualityJoinKey{.predicate_index = 0,
                                                         .member          = {0, 1, 0},
                                                         .query           = {0, 1, 1},
                                                         .domain          = KeyDomain::RangedByContainer,
                                                         .trait           = test_symbol(SymbolKind::Trait, "Cell"),
                                                         .field           = "x",
                                                         .container       = "volume"},
                                         EqualityJoinKey{.predicate_index = 2, .binding = 0, .member = {1}, .query = {0}}},
                                .branches = {{EqualityJoinKey{.predicate_index = 1,
                                                              .member          = {0, 0},
                                                              .query           = {0, 1},
                                                              .domain          = KeyDomain::Finite,
                                                              .trait           = test_symbol(SymbolKind::Trait, "Cell"),
                                                              .field           = "y"}},
                                             {EqualityJoinKey{.predicate_index = 1,
                                                              .member          = {1, 0},
                                                              .query           = {1, 1},
                                                              .domain          = KeyDomain::Finite,
                                                              .trait           = test_symbol(SymbolKind::Trait, "Cell"),
                                                              .field           = "y"}}}};
    InferredHandlerContract inferred;
    inferred.rule          = test_symbol(SymbolKind::Rule, "ResolveCellProbes");
    inferred.trigger       = trigger;
    inferred.domain_kind   = HandlerDomainKind::Pair;
    inferred.equality_join = plan;
    DecoratedProgram program;
    program.handler_contracts.push_back(inferred);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->handler_contracts.front().equality_join.has_value());
    CHECK(*loaded->handler_contracts.front().equality_join == plan);
    CHECK_FALSE(loaded->handler_contracts.front().spatial_join.has_value());

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: pair plans round-trip", "[artifact][pair-plans]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto literal = [](const std::string& value) {
        return std::make_shared<const ExprNode>(
            ExprNode::Variant{LiteralExpr{.kind = LiteralExpr::Kind::Float, .value = value}}, SourceLocation{});
    };
    InferredHandlerContract inferred;
    inferred.rule        = test_symbol(SymbolKind::Rule, "Sense");
    inferred.trigger     = {.kind = HandlerTriggerKind::Event, .symbol = test_symbol(SymbolKind::Event, "tick")};
    inferred.domain_kind = HandlerDomainKind::Pair;
    auto& plan           = inferred.pair_plan;
    plan.kind            = PairPlanKind::GridRegion;
    plan.rows            = RelationRowsPlan{.predicate_index = 1, .test = {0, 1}, .left_is_from = false};
    plan.union_branches  = {UnionBranch{.identity = EqualityJoinKey{.predicate_index = 0, .member = {0}, .query = {1}}},
                            UnionBranch{.rows = RelationRowsPlan{.predicate_index = 0, .test = {1}}}};
    plan.grid            = GridRegionPlan{.region_binding = 1,
                                          .trait          = test_symbol(SymbolKind::Trait, "Spot"),
                                          .container      = "board",
                                          .axes           = {GridRegionAxis{.field  = "x",
                                                                            .domain = KeyDomain::RangedByContainer,
                                                                            .lo     = literal("1.0"),
                                                                            .hi     = literal("3.0")},
                                                             GridRegionAxis{.field = "z", .center = literal("2.5")}},
                                          .radius_sq      = literal("4.0")};
    plan.bounded         = BoundedProductPlan{.binding = 1, .bound = 2};
    plan.location        = SourceLocation{"game.cactus", 7, 5};
    plan.warned          = true;
    DecoratedProgram program;
    program.handler_contracts.push_back(inferred);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    const auto& read = loaded->handler_contracts.front().pair_plan;
    CHECK(read.kind == PairPlanKind::GridRegion);
    REQUIRE(read.rows.has_value());
    CHECK(read.rows->test == ExprPath{0, 1});
    CHECK_FALSE(read.rows->left_is_from);
    REQUIRE(read.union_branches.size() == 2);
    CHECK(read.union_branches[0].identity == plan.union_branches[0].identity);
    CHECK(read.union_branches[1].rows->predicate_index == 0);
    REQUIRE(read.grid.has_value());
    CHECK(read.grid->container == "board");
    REQUIRE(read.grid->axes.size() == 2);
    CHECK(read.grid->axes[0].domain == KeyDomain::RangedByContainer);
    CHECK(std::get<LiteralExpr>(read.grid->axes[0].hi->expr).value == "3.0");
    CHECK(read.grid->axes[1].lo == nullptr);
    CHECK(std::get<LiteralExpr>(read.grid->axes[1].center->expr).value == "2.5");
    CHECK(std::get<LiteralExpr>(read.grid->radius_sq->expr).value == "4.0");
    REQUIRE(read.bounded.has_value());
    CHECK(read.bounded->bound == 2);
    CHECK(read.location.line == 7);
    CHECK(read.warned);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: a collider sweep plan round-trips", "[artifact][spatial-join][stdlib-physics]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Event, .symbol = test_symbol(SymbolKind::Event, "tick")};
    const SpatialJoinPlan plan{
        .dimension = SpatialJoinDimension::Volume3D,
        .left      = SpatialShape{.binding_index = 0, .kind = SpatialShapeKind::SweptCollider, .slots = {{1}}},
        .right     = SpatialShape{.binding_index = 1, .kind = SpatialShapeKind::Collider},
        .matched_predicate_index = 0,
        .source                  = SpatialJoinSource::Reduce};
    InferredHandlerContract inferred;
    inferred.rule         = test_symbol(SymbolKind::Rule, "MoveBullets");
    inferred.trigger      = trigger;
    inferred.domain_kind  = HandlerDomainKind::Pair;
    inferred.spatial_join = plan;
    DecoratedProgram program;
    program.handler_contracts.push_back(inferred);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->handler_contracts.front().spatial_join.has_value());
    CHECK(*loaded->handler_contracts.front().spatial_join == plan);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: a periodic phase dt reference round-trips", "[artifact][phase-activation]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto fixed_tick = make_symbol_id(SymbolKind::Phase, "std.core", "fixed_tick");
    auto blueprint        = std::make_shared<TemplateNode>();
    blueprint->name       = "Probe";
    ArchetypeTraitEntry entry{.trait_name = "Step"};
    entry.assignments.push_back(FieldAssignment{
        .name  = "dt",
        .value = std::make_unique<ExprNode>(
            ExprNode::Variant{MemberExpr{
                .object = std::make_unique<ExprNode>(ExprNode::Variant{IdentExpr{.name = "fixed_tick"}}, SourceLocation{}),
                .member            = "dt",
                .resolved_phase_dt = fixed_tick}},
            SourceLocation{})});
    blueprint->traits.push_back(std::move(entry));
    DecoratedProgram program;
    program.pub_templates.insert("Probe");
    program.template_parameters["Probe"] = {};
    program.template_blueprints["Probe"] = blueprint;

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "library", build_dir));
    auto symbols = artifact.extract_pub_symbols(build_dir / "library.cmod");
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(symbols.has_value());
    const auto& loaded = symbols->templates.at("Probe").blueprint;
    REQUIRE(loaded != nullptr);
    CHECK(std::get<MemberExpr>(loaded->traits.at(0).assignments.at(0).value->expr).resolved_phase_dt == fixed_tick);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: conditional expressions round-trip with their patterns", "[artifact][conditional-expressions]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto node = [](auto value) {
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(value)}, SourceLocation{});
    };
    const auto int_literal = [&](const std::string& value) {
        return node(LiteralExpr{.kind = LiteralExpr::Kind::Int, .value = value});
    };
    MatchExpr match{.subject = node(IdentExpr{.name = "level"})};
    match.arms.push_back(MatchArm{.pattern = int_literal("-1"), .body = int_literal("10")});
    match.arms.push_back(MatchArm{.pattern = node(IdentExpr{.name = "_"}), .body = int_literal("20")});
    IfExpr else_if{.condition = node(IdentExpr{.name = "b"}), .then_expr = int_literal("2"), .else_expr = int_literal("3")};
    IfExpr chain{.condition = node(IdentExpr{.name = "a"}), .then_expr = int_literal("1"), .else_expr = node(std::move(else_if))};

    auto blueprint  = std::make_shared<TemplateNode>();
    blueprint->name = "Probe";
    ArchetypeTraitEntry entry{.trait_name = "Step"};
    entry.assignments.push_back(FieldAssignment{.name = "picked", .value = node(std::move(match))});
    entry.assignments.push_back(FieldAssignment{.name = "tier", .value = node(std::move(chain))});
    blueprint->traits.push_back(std::move(entry));
    DecoratedProgram program;
    program.pub_templates.insert("Probe");
    program.template_parameters["Probe"] = {};
    program.template_blueprints["Probe"] = blueprint;

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "library", build_dir));
    auto symbols = artifact.extract_pub_symbols(build_dir / "library.cmod");
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(symbols.has_value());
    const auto& loaded = symbols->templates.at("Probe").blueprint;
    REQUIRE(loaded != nullptr);
    const auto& assignments = loaded->traits.at(0).assignments;

    const auto& loaded_match = std::get<MatchExpr>(assignments.at(0).value->expr);
    REQUIRE(loaded_match.arms.size() == 2);
    CHECK(std::get<LiteralExpr>(loaded_match.arms[0].pattern->expr).value == "-1");
    CHECK(is_wildcard_pattern(*loaded_match.arms[1].pattern));

    const auto& loaded_chain = std::get<IfExpr>(assignments.at(1).value->expr);
    const auto& loaded_else  = std::get<IfExpr>(loaded_chain.else_expr->expr);
    CHECK(std::get<LiteralExpr>(loaded_else.else_expr->expr).value == "3");

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: ranged fields and their container traits round-trip", "[artifact][ranged-fields]") {
    CHECK(ModuleArtifact::CURRENT_VERSION == 77);
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto node = [](auto value) {
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(value)}, SourceLocation{});
    };
    const auto volume = make_symbol_id(SymbolKind::Trait, "library", "Volume");
    TraitAccessExpr access{.object = node(IdentExpr{.name = "volume"}), .trait_name = "Volume"};
    access.resolved_trait_id = volume;
    auto lo = node(MemberExpr{.object = node(std::move(access)), .member = "min_x"});

    ResolvedTrait cell;
    cell.name   = "Cell";
    cell.is_pub = true;
    cell.fields.push_back(ResolvedField{.name = "volume", .type = make_entity_id_type(), .is_let = true});
    cell.fields.push_back(ResolvedField{
        .name  = "x",
        .type  = make_int_type(),
        .is_let = true,
        .range = ResolvedFieldRange{
            .lo = std::move(lo), .hi = node(LiteralExpr{.kind = LiteralExpr::Kind::Int, .value = "16"}),
            .containers = {volume}}});
    DecoratedProgram program;
    program.traits["Cell"] = cell;

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "library", build_dir));
    std::string name;
    auto loaded = artifact.load(build_dir / "library.cmod", name);
    auto symbols = artifact.extract_pub_symbols(build_dir / "library.cmod");
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    REQUIRE(symbols.has_value());
    for (const auto* trait : {&loaded->traits.at("Cell"), &symbols->traits.at("Cell")}) {
        CHECK_FALSE(trait->fields.at(0).range.has_value());
        const auto& range = trait->fields.at(1).range;
        REQUIRE(range.has_value());
        CHECK(range->containers == std::vector{volume});
        const auto& member = std::get<MemberExpr>(range->lo->expr);
        CHECK(member.member == "min_x");
        CHECK(std::get<TraitAccessExpr>(member.object->expr).resolved_trait_id == volume);
        CHECK(std::get<LiteralExpr>(range->hi->expr).value == "16");
    }

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: clamped field bounds round-trip", "[artifact][clamped-fields]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto node = [](auto value) {
        return std::make_shared<ExprNode>(ExprNode::Variant{std::move(value)}, SourceLocation{});
    };
    ResolvedTrait health;
    health.name   = "Health";
    health.is_pub = true;
    health.fields.push_back(ResolvedField{.name = "max_hp", .type = make_float_type(), .is_let = true});
    health.fields.push_back(ResolvedField{
        .name   = "hp",
        .type   = make_float_type(),
        .is_var = true,
        .clamp  = ResolvedFieldClamp{
             .min = ResolvedClampBound{.expr = node(LiteralExpr{.kind = LiteralExpr::Kind::Float, .value = "0.5"})},
             .max = ResolvedClampBound{.expr = node(IdentExpr{.name = "max_hp"}), .let_field = "max_hp"}}});
    DecoratedProgram program;
    program.traits["Health"] = health;

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "library", build_dir));
    std::string name;
    auto loaded  = artifact.load(build_dir / "library.cmod", name);
    auto symbols = artifact.extract_pub_symbols(build_dir / "library.cmod");
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    REQUIRE(symbols.has_value());
    for (const auto* trait : {&loaded->traits.at("Health"), &symbols->traits.at("Health")}) {
        CHECK_FALSE(trait->fields.at(0).clamp.has_value());
        const auto& clamp = trait->fields.at(1).clamp;
        REQUIRE(clamp.has_value());
        REQUIRE(clamp->min.has_value());
        CHECK(clamp->min->let_field.empty());
        CHECK(std::get<LiteralExpr>(clamp->min->expr->expr).value == "0.5");
        REQUIRE(clamp->max.has_value());
        CHECK(clamp->max->let_field == "max_hp");
    }

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: trait dimensions and cell accesses round-trip", "[artifact][trait-dimensions]") {
    CHECK(ModuleArtifact::CURRENT_VERSION == 77);
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto node = [](auto value) {
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(value)}, SourceLocation{});
    };
    const auto room = make_symbol_id(SymbolKind::Trait, "library", "Room");
    TraitAccessExpr access{.object = node(IdentExpr{.name = "Room"}), .trait_name = "Room"};
    access.resolved_trait_id = room;
    access.cell              = true;
    access.short_form        = true;
    access.cell_keys.push_back(node(LiteralExpr{.kind = LiteralExpr::Kind::Int, .value = "3"}));
    auto read = node(MemberExpr{.object = node(std::move(access)), .member = "gas"});

    ResolvedTrait trait;
    trait.name   = "Room";
    trait.is_pub = true;
    trait.fields.push_back(ResolvedField{.name = "width", .type = make_int_type(), .is_let = true});
    trait.fields.push_back(ResolvedField{.name = "gas", .type = make_float_type(), .is_var = true});
    trait.dimensions.push_back(ResolvedDimension{
        .name  = "x",
        .type  = make_int_type(),
        .range = ResolvedFieldRange{.lo = node(LiteralExpr{.kind = LiteralExpr::Kind::Int, .value = "0"}),
                                    .hi = std::move(read)}});
    DecoratedProgram program;
    program.traits["Room"] = trait;

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "library", build_dir));
    std::string name;
    auto loaded = artifact.load(build_dir / "library.cmod", name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    const auto& loaded_trait = loaded->traits.at("Room");
    REQUIRE(loaded_trait.dimensions.size() == 1);
    CHECK(loaded_trait.dimensions[0].name == "x");
    CHECK(loaded_trait.dimensions[0].type.kind == TypeKind::Int);
    REQUIRE(loaded_trait.dimensions[0].range.has_value());
    const auto& member = std::get<MemberExpr>(loaded_trait.dimensions[0].range->hi->expr);
    const auto& cell   = std::get<TraitAccessExpr>(member.object->expr);
    CHECK(cell.cell);
    CHECK(cell.short_form);
    REQUIRE(cell.cell_keys.size() == 1);
    CHECK(std::get<LiteralExpr>(cell.cell_keys[0]->expr).value == "3");

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: artifact from before collider sweep plans is rejected", "[artifact][spatial-join]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    fs::create_directories(build_dir);

    auto path = build_dir / "collider.cmod";
    {
        std::ofstream out(path, std::ios::binary);
        out.write("CMOD", 4);
        const char previous_version = 24;
        out.write(&previous_version, 1);
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    std::string name;
    CHECK_FALSE(artifact.load(path, name).has_value());
    REQUIRE(errors.has_errors());
    CHECK(errors.diagnostics()[0].message.contains("incompatible module artifact version"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: artifact from before module imports is rejected", "[artifact][rule-groups]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    fs::create_directories(build_dir);

    auto path = build_dir / "imports.cmod";
    {
        std::ofstream out(path, std::ios::binary);
        out.write("CMOD", 4);
        const char previous_version = 25;
        out.write(&previous_version, 1);
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    std::string name;
    CHECK_FALSE(artifact.load(path, name).has_value());
    REQUIRE(errors.has_errors());
    CHECK(errors.diagnostics()[0].message.contains("incompatible module artifact version"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: artifact from before rule reductions is rejected", "[artifact][rule-reduce]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    fs::create_directories(build_dir);

    auto path = build_dir / "reduce.cmod";
    {
        std::ofstream out(path, std::ios::binary);
        out.write("CMOD", 4);
        const char previous_version = 23;
        out.write(&previous_version, 1);
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    std::string name;
    CHECK_FALSE(artifact.load(path, name).has_value());
    REQUIRE(errors.has_errors());
    CHECK(errors.diagnostics()[0].message.contains("incompatible module artifact version"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: a reduction plan round-trips", "[artifact][rule-reduce]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto tick = test_symbol(SymbolKind::Event, "tick");
    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Event, .symbol = tick};

    const ReductionPlan grouped{.group_binding = 1,
                                .reducers      = {ReducerKind::Count, ReducerKind::Sum, ReducerKind::Min,
                                                  ReducerKind::Max, ReducerKind::Any, ReducerKind::FirstHit}};
    const ReductionPlan global{.group_binding = std::nullopt, .reducers = {ReducerKind::Count}};
    DecoratedProgram program;
    for (const auto& [name, plan] : {std::pair{"Grouped", grouped}, std::pair{"Global", global}}) {
        InferredHandlerContract inferred;
        inferred.rule        = test_symbol(SymbolKind::Rule, name);
        inferred.trigger     = trigger;
        inferred.domain_kind = HandlerDomainKind::Pair;
        inferred.reduction   = plan;
        program.handler_contracts.push_back(inferred);
    }
    InferredHandlerContract plain;
    plain.rule    = test_symbol(SymbolKind::Rule, "Plain");
    plain.trigger = trigger;
    program.handler_contracts.push_back(plain);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);

    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->handler_contracts.size() == 3);
    CHECK(loaded->handler_contracts[0].reduction == grouped);
    CHECK(loaded->handler_contracts[1].reduction == global);
    CHECK_FALSE(loaded->handler_contracts[2].reduction.has_value());

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: clause stages round-trip", "[artifact][staging]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const RuleStaging staging{.where     = {ClauseStage::Activation, ClauseStage::BindingRight, ClauseStage::Row},
                              .order_by  = {ClauseStage::BindingLeft},
                              .reducers  = {ClauseStage::Activation, ClauseStage::Row}};
    DecoratedProgram program;
    InferredHandlerContract inferred;
    inferred.rule    = test_symbol(SymbolKind::Rule, "Staged");
    inferred.trigger = ResolvedHandlerTrigger{.kind = HandlerTriggerKind::Event, .symbol = test_symbol(SymbolKind::Event, "tick")};
    inferred.staging = staging;
    program.handler_contracts.push_back(inferred);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);

    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->handler_contracts.size() == 1);
    CHECK(loaded->handler_contracts[0].staging == staging);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: contracts that omit project capabilities round-trip as empty",
          "[artifact][extern-rule][projects]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto tick = test_symbol(SymbolKind::Event, "tick");
    const auto host = test_symbol(SymbolKind::Rule, "LegacyHost");
    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Event, .symbol = tick};

    InferredHandlerContract inferred;
    inferred.rule    = host;
    inferred.trigger = trigger;

    DecoratedProgram program;
    program.handler_contracts.push_back(inferred);
    program.execution_graph.handlers.push_back(HandlerNode{.identity       = {.rule = host, .trigger = trigger},
                                                           .implementation = HandlerImplementationKind::External});

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);

    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->handler_contracts.size() == 1);
    CHECK(loaded->handler_contracts.front().projects.empty());
    REQUIRE(loaded->execution_graph.handlers.size() == 1);
    CHECK(loaded->execution_graph.handlers.front().contract.projects.empty());

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: set command capabilities round-trip", "[artifact][deferred-set]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto tick   = test_symbol(SymbolKind::Event, "tick");
    const auto host   = test_symbol(SymbolKind::Rule, "Healer");
    const auto health = test_symbol(SymbolKind::Trait, "Health");
    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Event, .symbol = tick};
    const std::vector<InferredHandlerCommand> commands{
        {.kind = HandlerCommandKind::Set, .target = health, .patched = FieldAccess{.all = false, .fields = {"hp"}}}};

    InferredHandlerContract inferred;
    inferred.rule     = host;
    inferred.trigger  = trigger;
    inferred.commands = commands;

    DecoratedProgram program;
    program.handler_contracts.push_back(inferred);
    program.execution_graph.handlers.push_back(
        HandlerNode{.identity = {.rule = host, .trigger = trigger},
                    .contract = static_cast<const HandlerContract&>(inferred)});

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);

    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->handler_contracts.size() == 1);
    CHECK(loaded->handler_contracts.front().commands == commands);
    REQUIRE(loaded->execution_graph.handlers.size() == 1);
    CHECK(loaded->execution_graph.handlers.front().contract.commands == commands);
    CHECK(ModuleArtifact::CURRENT_VERSION == 77);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: project capability serialization is deterministic", "[artifact][extern-rule][projects]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto first  = test_symbol(SymbolKind::Trait, "FirstProjection");
    const auto second = test_symbol(SymbolKind::Trait, "SecondProjection");
    const auto tick   = test_symbol(SymbolKind::Event, "tick");
    const auto host   = test_symbol(SymbolKind::Rule, "Host");
    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Event, .symbol = tick};

    const auto make_program = [&](const std::vector<SymbolId>& insertion_order) {
        DecoratedProgram program;
        InferredHandlerContract contract;
        contract.rule    = host;
        contract.trigger = trigger;
        for (const auto& project : insertion_order) {
            contract.projects.insert(project);
        }
        program.handler_contracts.push_back(contract);
        return program;
    };
    const auto read_bytes = [](const fs::path& path) {
        std::ifstream input(path, std::ios::binary);
        return std::vector<char>(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(make_program({second, first}), "runtime.lib", build_dir));
    const auto first_bytes = read_bytes(build_dir / "runtime.lib.cmod");
    REQUIRE(artifact.save(make_program({first, second}), "runtime.lib", build_dir));
    const auto second_bytes = read_bytes(build_dir / "runtime.lib.cmod");

    REQUIRE_FALSE(errors.has_errors());
    CHECK(first_bytes == second_bytes);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: pair-domain handler contract round-trips through save/load",
          "[artifact][pair-relations][4.2]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto dynamic_body   = test_symbol(SymbolKind::Trait, "DynamicBody");
    const auto solid          = test_symbol(SymbolKind::Trait, "Solid");
    const auto ground_contact = test_symbol(SymbolKind::Trait, "GroundContact");
    const auto contact_event  = test_symbol(SymbolKind::Event, "Contact");
    const auto tick           = test_symbol(SymbolKind::Event, "tick");
    const auto detect         = test_symbol(SymbolKind::Rule, "DetectContacts");
    const ResolvedHandlerTrigger tick_trigger{.kind = HandlerTriggerKind::Event, .symbol = tick};
    const HandlerIdentity detect_handler{.rule = detect, .trigger = tick_trigger};

    HandlerContract contract;
    contract.domain_kind   = HandlerDomainKind::Pair;
    contract.pair_bindings = {
        RelationBinding{.name = "body", .required_traits = {dynamic_body}},
        RelationBinding{.name = "wall", .required_traits = {solid}, .excluded_traits = {dynamic_body}},
    };
    contract.reads       = {dynamic_body, solid};
    contract.bound_reads = {
        BoundTraitAccess{.binding_index = 0, .trait = dynamic_body},
        BoundTraitAccess{.binding_index = 1, .trait = solid},
    };
    contract.projects = {ground_contact};
    contract.emits    = {contact_event};

    InferredHandlerContract inferred;
    static_cast<HandlerContract&>(inferred) = contract;
    inferred.rule                           = detect;
    inferred.trigger                        = tick_trigger;

    DecoratedProgram prog;
    prog.handler_contracts.push_back(inferred);
    prog.execution_graph.handlers.push_back(
        HandlerNode{.identity = detect_handler, .contract = contract, .declaration_order = {.declaration_index = 0}});

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(prog, "runtime.lib", build_dir));
    std::string module_name;
    auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());

    REQUIRE(loaded->handler_contracts.size() == 1);
    const auto& loaded_contract = loaded->handler_contracts[0];
    CHECK(loaded_contract.domain_kind == HandlerDomainKind::Pair);
    CHECK_FALSE(loaded_contract.is_selectionless());
    REQUIRE(loaded_contract.pair_bindings.size() == 2);
    CHECK(loaded_contract.pair_bindings[0].name == "body");
    CHECK(loaded_contract.pair_bindings[0].required_traits == std::vector<SymbolId>{dynamic_body});
    CHECK(loaded_contract.pair_bindings[1].name == "wall");
    CHECK(loaded_contract.pair_bindings[1].required_traits == std::vector<SymbolId>{solid});
    CHECK(loaded_contract.pair_bindings[0].excluded_traits.empty());
    CHECK(loaded_contract.pair_bindings[1].excluded_traits == std::vector<SymbolId>{dynamic_body});
    CHECK(loaded_contract.bound_reads.size() == 2);
    CHECK(std::ranges::find(loaded_contract.bound_reads, BoundTraitAccess{.binding_index = 0, .trait = dynamic_body}) !=
          loaded_contract.bound_reads.end());
    CHECK(std::ranges::find(loaded_contract.bound_reads, BoundTraitAccess{.binding_index = 1, .trait = solid}) !=
          loaded_contract.bound_reads.end());
    CHECK(loaded_contract.projects.contains(ground_contact));
    CHECK_FALSE(loaded_contract.writes.contains(ground_contact));
    CHECK(loaded_contract.emits.contains(contact_event));

    REQUIRE(loaded->execution_graph.handlers.size() == 1);
    CHECK(loaded->execution_graph.handlers[0].contract.domain_kind == HandlerDomainKind::Pair);
    CHECK(loaded->execution_graph.handlers[0].contract.pair_bindings.size() == 2);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: selectionless and unary contracts still round-trip after pair-domain extension",
          "[artifact][pair-relations][4.2]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto position             = test_symbol(SymbolKind::Trait, "Position");
    const auto tick                 = test_symbol(SymbolKind::Event, "tick");
    const auto selectionless_system = test_symbol(SymbolKind::Rule, "Once");
    const auto unary_system         = test_symbol(SymbolKind::Rule, "Move");
    const ResolvedHandlerTrigger tick_trigger{.kind = HandlerTriggerKind::Event, .symbol = tick};

    HandlerContract selectionless;
    selectionless.domain_kind = HandlerDomainKind::Selectionless;

    HandlerContract unary;
    unary.domain_kind = HandlerDomainKind::Unary;
    unary.selection   = {position};
    unary.reads       = {position};
    unary.writes      = {position};

    InferredHandlerContract inferred_selectionless;
    static_cast<HandlerContract&>(inferred_selectionless) = selectionless;
    inferred_selectionless.rule                           = selectionless_system;
    inferred_selectionless.trigger                        = tick_trigger;

    InferredHandlerContract inferred_unary;
    static_cast<HandlerContract&>(inferred_unary) = unary;
    inferred_unary.rule                           = unary_system;
    inferred_unary.trigger                        = tick_trigger;

    DecoratedProgram prog;
    prog.handler_contracts = {inferred_selectionless, inferred_unary};

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(prog, "runtime.lib", build_dir));
    std::string module_name;
    auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());

    REQUIRE(loaded->handler_contracts.size() == 2);
    CHECK(loaded->handler_contracts[0].domain_kind == HandlerDomainKind::Selectionless);
    CHECK(loaded->handler_contracts[0].is_selectionless());
    CHECK(loaded->handler_contracts[0].pair_bindings.empty());
    CHECK(loaded->handler_contracts[1].domain_kind == HandlerDomainKind::Unary);
    CHECK_FALSE(loaded->handler_contracts[1].is_selectionless());
    CHECK(loaded->handler_contracts[1].selection == std::vector<SymbolId>{position});

    fs::remove_all(build_dir, ec);
}

// ── Invalid magic ─────────────────────────────────────────────────────────────

TEST_CASE("ModuleArtifact: invalid magic rejected", "[artifact]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    fs::create_directories(build_dir);

    auto path = build_dir / "bad.cmod";
    {
        std::ofstream out(path, std::ios::binary);
        out.write("JUNK", 4);
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    std::string name;
    auto result = artifact.load(path, name);
    CHECK_FALSE(result.has_value());
    CHECK(errors.has_errors());

    fs::remove_all(build_dir, ec);
}

// ── Field-level contract access (module-artifact) ───────────────────────────

static DecoratedProgram field_access_program(bool reverse_insertion) {
    const auto tick   = test_symbol(SymbolKind::Event, "tick");
    const auto match  = test_symbol(SymbolKind::Trait, "Match");
    const auto health = test_symbol(SymbolKind::Trait, "Health");
    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Event, .symbol = tick};
    const HandlerIdentity writer{.rule = test_symbol(SymbolKind::Rule, "EndMatch"), .trigger = trigger};
    const HandlerIdentity reader{.rule = test_symbol(SymbolKind::Rule, "Scoreboard"), .trigger = trigger};

    InferredHandlerContract writes_over;
    writes_over.rule    = writer.rule;
    writes_over.trigger = trigger;
    writes_over.reads   = {match, health};
    writes_over.writes  = {match};
    if (reverse_insertion) {
        writes_over.read_fields[health] = FieldAccess{.all = false, .fields = {"hp", "armor"}};
        writes_over.read_fields[match]  = FieldAccess{.all = false, .fields = {"over"}};
    } else {
        writes_over.read_fields[match]  = FieldAccess{.all = false, .fields = {"over"}};
        writes_over.read_fields[health] = FieldAccess{.all = false, .fields = {"armor", "hp"}};
    }
    writes_over.write_fields[match] = FieldAccess{.all = false, .fields = {"over"}};

    HandlerContract reads_all;
    reads_all.reads              = {match};
    reads_all.read_fields[match] = FieldAccess{.all = true, .fields = {}};

    DecoratedProgram program;
    program.handler_contracts.push_back(writes_over);
    program.execution_graph.handlers.push_back(
        HandlerNode{.identity = writer, .contract = static_cast<const HandlerContract&>(writes_over)});
    program.execution_graph.handlers.push_back(
        HandlerNode{.identity = reader, .implementation = HandlerImplementationKind::External, .contract = reads_all});
    program.execution_graph.schedule_edges.push_back(
        ScheduleEdge{.before           = writer,
                     .after            = reader,
                     .kind             = ScheduleEdgeKind::DataConflict,
                     .orientation      = ScheduleEdgeOrientation::WriterBeforeReader,
                     .trait_provenance = {match},
                     .field_provenance = {
                         FieldProvenance{.trait = match, .access = FieldAccess{.all = false, .fields = {"over"}}}}});
    return program;
}

static std::string read_file_bytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

TEST_CASE("ModuleArtifact: field-level contract access and edge provenance round-trip",
          "[artifact][handler-contracts]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto program = field_access_program(false);
    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());

    REQUIRE(loaded->handler_contracts.size() == 1);
    CHECK(loaded->handler_contracts[0].read_fields == program.handler_contracts[0].read_fields);
    CHECK(loaded->handler_contracts[0].write_fields == program.handler_contracts[0].write_fields);
    REQUIRE(loaded->execution_graph.handlers.size() == 2);
    for (std::size_t index = 0; index < 2; ++index) {
        const auto& expected = program.execution_graph.handlers[index].contract;
        const auto& actual   = loaded->execution_graph.handlers[index].contract;
        CHECK(actual.read_fields == expected.read_fields);
        CHECK(actual.write_fields == expected.write_fields);
    }
    REQUIRE(loaded->execution_graph.schedule_edges.size() == 1);
    CHECK(loaded->execution_graph.schedule_edges[0].field_provenance ==
          program.execution_graph.schedule_edges[0].field_provenance);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: field-level access serializes deterministically", "[artifact][handler-contracts]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(field_access_program(false), "first", build_dir));
    REQUIRE(artifact.save(field_access_program(true), "second", build_dir));
    const auto first  = read_file_bytes(build_dir / "first.cmod");
    const auto second = read_file_bytes(build_dir / "second.cmod");
    // The module name differs; everything after it must match.
    CHECK(first.substr(first.find("first") + 5) == second.substr(second.find("second") + 6));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: a contract's iteration order round-trips", "[artifact][rule-order-by]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Event, .symbol = test_symbol(SymbolKind::Event, "tick")};
    const BindingOrder binding_order{.seen = {true, false}, .by_commands = {false, true}, .kept_rows = {true, true}};
    DecoratedProgram program;
    for (const auto& [name, order] : {std::pair{"Ordered", IterationOrder::Creation},
                                      std::pair{"Free", IterationOrder::Free},
                                      std::pair{"SelfOnly", IterationOrder::SelfCommands}}) {
        InferredHandlerContract inferred;
        inferred.rule            = test_symbol(SymbolKind::Rule, name);
        inferred.trigger         = trigger;
        inferred.domain_kind     = HandlerDomainKind::Unary;
        inferred.iteration_order = order;
        inferred.binding_order   = binding_order;
        inferred.prefix_fold     = PrefixFold{.older            = SourceLocation("a.cactus", 7, 9),
                                          .newest_first     = true,
                                          .blocker          = "`keep`",
                                          .blocker_location = SourceLocation("a.cactus", 9, 5)};
        inferred.older_calls     = {SourceLocation("a.cactus", 7, 9)};
        inferred.tree_access     = TreeAccess{.target   = 1,
                                          .step     = TreeStep::Child,
                                          .join     = SourceLocation("a.cactus", 7, 9),
                                          .reads    = {TreeRead{.trait    = make_symbol_id(SymbolKind::Trait, "game", "Total"),
                                                                .binding  = 0,
                                                                .location = SourceLocation("a.cactus", 8, 3),
                                                                .kept     = true}},
                                          .blockers = {WalkBlocker{.reason   = "has `limit:`",
                                                                   .location = SourceLocation("a.cactus", 9, 5)}}};
        program.handler_contracts.push_back(inferred);
        program.execution_graph.handlers.push_back(HandlerNode{
            .identity = HandlerIdentity{.rule = inferred.rule, .trigger = trigger}, .contract = static_cast<const HandlerContract&>(inferred)});
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);

    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->handler_contracts.size() == 3);
    CHECK(loaded->handler_contracts[0].iteration_order == IterationOrder::Creation);
    CHECK(loaded->handler_contracts[1].iteration_order == IterationOrder::Free);
    CHECK(loaded->handler_contracts[2].iteration_order == IterationOrder::SelfCommands);
    CHECK(loaded->handler_contracts[0].binding_order == binding_order);
    CHECK(loaded->handler_contracts[0].prefix_fold == program.handler_contracts[0].prefix_fold);
    CHECK(loaded->handler_contracts[0].tree_access == program.handler_contracts[0].tree_access);
    REQUIRE(loaded->handler_contracts[0].older_calls.size() == 1);
    CHECK(loaded->handler_contracts[0].older_calls[0].line == 7);
    REQUIRE(loaded->execution_graph.handlers.size() == 3);
    CHECK(loaded->execution_graph.handlers[0].contract.iteration_order == IterationOrder::Creation);
    CHECK(loaded->execution_graph.handlers[1].contract.iteration_order == IterationOrder::Free);
    CHECK(loaded->execution_graph.handlers[2].contract.iteration_order == IterationOrder::SelfCommands);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: command and projection target classes and native spawns round-trip", "[artifact][archetype-reachability]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Event, .symbol = test_symbol(SymbolKind::Event, "tick")};
    const auto dying = test_symbol(SymbolKind::Trait, "Dying");
    InferredHandlerContract inferred;
    inferred.rule    = test_symbol(SymbolKind::Rule, "Doom");
    inferred.trigger = trigger;
    inferred.commands = {
        InferredHandlerCommand{.kind     = HandlerCommandKind::Add,
                               .target   = dying,
                               .patched  = FieldAccess{.all = true},
                               .entities = {EntityTarget{.kind = EntityTargetKind::Self},
                                            EntityTarget{.kind = EntityTargetKind::PairBinding, .binding_index = 1},
                                            EntityTarget{.kind   = EntityTargetKind::Named,
                                                         .symbol = test_symbol(SymbolKind::Entity, "Game")},
                                            EntityTarget{.kind   = EntityTargetKind::Spawned,
                                                         .symbol = test_symbol(SymbolKind::Template, "Enemy")},
                                            EntityTarget{.kind = EntityTargetKind::Unknown}}},
        InferredHandlerCommand{.kind     = HandlerCommandKind::Spawn,
                               .target   = test_symbol(SymbolKind::Template, "Enemy"),
                               .attaches = true},
        InferredHandlerCommand{.kind = HandlerCommandKind::Spawn, .target = test_symbol(SymbolKind::Template, "Tree")}};
    inferred.projects    = {dying};
    inferred.projections   = {InferredProjection{.trait    = dying,
                                                 .entities = {EntityTarget{.kind = EntityTargetKind::Self}},
                                                 .fields   = FieldAccess{.all = false, .fields = {"glow", "size"}}}};
    inferred.native_spawns = {test_symbol(SymbolKind::Func, "spawn_template")};
    inferred.feed.children = {
        FeedNode{.kind = FeedKind::Emit, .symbol = test_symbol(SymbolKind::Event, "Knock"), .targeted = true},
        FeedNode{.kind     = FeedKind::Alt,
                 .children = {FeedNode{.kind = FeedKind::Seq,
                                       .children = {FeedNode{.kind    = FeedKind::Command,
                                                             .symbol  = dying,
                                                             .command = HandlerCommandKind::Add}}},
                              FeedNode{.kind     = FeedKind::Many,
                                       .children = {FeedNode{.kind   = FeedKind::NativeSpawn,
                                                             .symbol = test_symbol(SymbolKind::Func, "spawn_template")}}}}}};

    DecoratedProgram program;
    program.handler_contracts.push_back(inferred);
    program.execution_graph.handlers.push_back(HandlerNode{.identity = HandlerIdentity{.rule = inferred.rule, .trigger = trigger},
                                                           .contract = static_cast<const HandlerContract&>(inferred)});

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);

    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->handler_contracts.size() == 1);
    CHECK(loaded->handler_contracts[0].commands == inferred.commands);
    CHECK(loaded->handler_contracts[0].projections == inferred.projections);
    REQUIRE(loaded->execution_graph.handlers.size() == 1);
    CHECK(loaded->execution_graph.handlers[0].contract.commands == inferred.commands);
    CHECK(loaded->execution_graph.handlers[0].contract.projections == inferred.projections);
    CHECK(loaded->execution_graph.handlers[0].contract.native_spawns == inferred.native_spawns);
    CHECK(loaded->execution_graph.handlers[0].contract.feed == inferred.feed);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: write kinds, set patches, effect actions and channel edges round-trip",
          "[artifact][handler-contracts][write-kinds]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Event, .symbol = test_symbol(SymbolKind::Event, "tick")};
    const auto tally  = test_symbol(SymbolKind::Trait, "Tally");
    const auto health = test_symbol(SymbolKind::Trait, "Health");
    InferredHandlerContract inferred;
    inferred.rule    = test_symbol(SymbolKind::Rule, "Count");
    inferred.trigger = trigger;
    inferred.write_kinds[tally] = {{"best", FieldWriteKind{.kind = WriteKind::Join, .op = JoinOp::Min}},
                                   {"flag", FieldWriteKind{.kind = WriteKind::Join, .op = JoinOp::And}},
                                   {"name", FieldWriteKind{.kind = WriteKind::Assign}},
                                   {"total", FieldWriteKind{.kind = WriteKind::Accum}}};
    inferred.commands = {InferredHandlerCommand{.kind = HandlerCommandKind::Set, .target = health,
                                                .patched = FieldAccess{.all = false, .fields = {"hp"}}},
                         InferredHandlerCommand{.kind = HandlerCommandKind::Remove, .target = health}};
    inferred.effects     = {"graphics", "input"};
    inferred.effect_acts = {"graphics"};

    DecoratedProgram program;
    program.handler_contracts.push_back(inferred);
    const HandlerIdentity first{.rule = inferred.rule, .trigger = trigger};
    const HandlerIdentity second{.rule = test_symbol(SymbolKind::Rule, "Other"), .trigger = trigger};
    program.execution_graph.handlers.push_back(
        HandlerNode{.identity = first, .contract = static_cast<const HandlerContract&>(inferred)});
    program.execution_graph.schedule_edges.push_back(ScheduleEdge{.before             = first,
                                                                  .after              = second,
                                                                  .kind               = ScheduleEdgeKind::ChannelConflict,
                                                                  .orientation        = ScheduleEdgeOrientation::Explicit,
                                                                  .channel_provenance = {"add/remove test.Health"}});

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);

    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->execution_graph.handlers.size() == 1);
    for (const HandlerContract* contract :
         {static_cast<const HandlerContract*>(&loaded->handler_contracts.at(0)), &loaded->execution_graph.handlers[0].contract}) {
        CHECK(contract->write_kinds == inferred.write_kinds);
        CHECK(contract->commands == inferred.commands);
        CHECK(contract->effects == inferred.effects);
        CHECK(contract->effect_acts == inferred.effect_acts);
    }
    REQUIRE(loaded->execution_graph.schedule_edges.size() == 1);
    const auto& edge = loaded->execution_graph.schedule_edges[0];
    CHECK(edge.kind == ScheduleEdgeKind::ChannelConflict);
    CHECK(edge.channel_provenance == std::vector<std::string>{"add/remove test.Health"});

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: every schedule edge reason and every tree walk round-trip", "[artifact][handler-execution-graph]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Event, .symbol = test_symbol(SymbolKind::Event, "tick")};
    const auto handler = [&](const std::string& name) {
        return HandlerIdentity{.rule = test_symbol(SymbolKind::Rule, name), .trigger = trigger};
    };
    const std::vector<ScheduleEdgeOrientation> reasons{ScheduleEdgeOrientation::Explicit,
                                                       ScheduleEdgeOrientation::WriterBeforeReader,
                                                       ScheduleEdgeOrientation::ImporterBeforePublicGroup,
                                                       ScheduleEdgeOrientation::DerivationAfterWriters};
    DecoratedProgram program;
    for (std::size_t i = 0; i < reasons.size(); ++i) {
        program.execution_graph.schedule_edges.push_back(ScheduleEdge{.before      = handler("A" + std::to_string(i)),
                                                                      .after       = handler("B" + std::to_string(i)),
                                                                      .kind        = ScheduleEdgeKind::DataConflict,
                                                                      .orientation = reasons[i]});
    }
    program.execution_graph.tree_walks = {TreeWalk{.handlers = {handler("A0"), handler("B0")}, .parents_first = true},
                                          TreeWalk{.handlers = {handler("A1")}, .parents_first = false}};

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);

    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->execution_graph.schedule_edges.size() == reasons.size());
    for (std::size_t i = 0; i < reasons.size(); ++i) {
        CHECK(loaded->execution_graph.schedule_edges[i].orientation == reasons[i]);
    }
    REQUIRE(loaded->execution_graph.tree_walks.size() == 2);
    for (std::size_t i = 0; i < 2; ++i) {
        CHECK(loaded->execution_graph.tree_walks[i].handlers == program.execution_graph.tree_walks[i].handlers);
        CHECK(loaded->execution_graph.tree_walks[i].parents_first == program.execution_graph.tree_walks[i].parents_first);
    }

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: artifact from before field-level contracts is rejected", "[artifact][handler-contracts]") {
    CHECK(ModuleArtifact::CURRENT_VERSION == 77);
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    fs::create_directories(build_dir);

    auto path = build_dir / "trait-level.cmod";
    {
        std::ofstream out(path, std::ios::binary);
        out.write("CMOD", 4);
        const char previous_version = 17;
        out.write(&previous_version, 1);
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    std::string name;
    CHECK_FALSE(artifact.load(path, name).has_value());
    CHECK(errors.has_errors());

    fs::remove_all(build_dir, ec);
}
// ── Named entity access (module-artifact) ───────────────────────────────────

static DecoratedProgram named_access_program(ProgramNode& ast, ErrorReporter& errors) {
    Lexer lexer(R"(module library
event tick
pub trait Match:
    var over: bool = false
    var score: int = 0
pub trait Rival:
    var rival: entity_id
pub entity Game:
    Match
pub entity Boss:
    Rival
pub template Minion:
    Rival:
        rival = Boss
rule Score:
    when:
        not Game[Match].over
    on tick:
        Game[Match].score += 1
)",
                "library.cactus",
                errors);
    Parser parser(lexer.tokenize(), errors);
    ast = parser.parse_program();
    SemanticAnalyzer analyzer(errors);
    return analyzer.analyze(ast);
}

TEST_CASE("ModuleArtifact: named-entity contract data, pub entities, and entity values round-trip",
          "[artifact][named-entity]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    ProgramNode ast;
    const auto program = named_access_program(ast, errors);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(program.handler_contracts.size() == 1);
    const auto& source_contract = program.handler_contracts[0];
    REQUIRE_FALSE(source_contract.named_requirements.empty());

    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "library", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "library.cmod", module_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());

    const auto game  = make_symbol_id(SymbolKind::Entity, "library", "Game");
    const auto match = make_symbol_id(SymbolKind::Trait, "library", "Match");
    REQUIRE(loaded->handler_contracts.size() == 1);
    const auto& contract = loaded->handler_contracts[0];
    CHECK(contract.named_reads == source_contract.named_reads);
    CHECK(contract.named_writes == source_contract.named_writes);
    CHECK(contract.named_requirements == std::vector<NamedRequirement>{{.entity = game, .trait = match}});
    CHECK(contract.named_reads.at(game).at(match) == FieldAccess{.all = false, .fields = {"over", "score"}});
    CHECK(contract.named_writes.at(game).at(match) == FieldAccess{.all = false, .fields = {"score"}});
    REQUIRE(loaded->execution_graph.handlers.size() == 1);
    CHECK(loaded->execution_graph.handlers[0].contract.named_requirements == contract.named_requirements);
    CHECK_FALSE(loaded->execution_graph.handlers[0].contract.splittable_per_entity());

    CHECK(loaded->pub_entities == program.pub_entities);
    auto symbols = artifact.extract_pub_symbols(build_dir / "library.cmod");
    REQUIRE(symbols.has_value());
    REQUIRE(symbols->entities.contains("Game"));
    CHECK(symbols->entities.at("Game").symbol_id == game);
    CHECK(symbols->entities.at("Game").traits == std::vector<SymbolId>{match});

    REQUIRE(symbols->templates.contains("Minion"));
    const auto& blueprint = symbols->templates.at("Minion").blueprint;
    REQUIRE(blueprint != nullptr);
    REQUIRE(blueprint->traits.size() == 1);
    const auto& value = std::get<IdentExpr>(blueprint->traits[0].assignments[0].value->expr);
    CHECK(value.resolved_entity_id == make_symbol_id(SymbolKind::Entity, "library", "Boss"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: named call arguments and struct construction round-trip", "[artifact][const]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto squad = make_symbol_id(SymbolKind::Struct, "library", "Squad");
    auto literal     = [](const char* value) {
        return std::make_unique<ExprNode>(
            ExprNode::Variant{LiteralExpr{.kind = LiteralExpr::Kind::Int, .value = value}}, SourceLocation{});
    };
    CallExpr call;
    call.callee = std::make_unique<ExprNode>(ExprNode::Variant{IdentExpr{.name = "Squad"}}, SourceLocation{});
    call.resolved_struct_id = squad;
    call.args.push_back(literal("3"));
    call.args.push_back(literal("1"));
    call.arg_names = {"size", "lead"};

    auto blueprint  = std::make_shared<TemplateNode>();
    blueprint->name = "Probe";
    ArchetypeTraitEntry entry{.trait_name = "Roster"};
    entry.assignments.push_back(FieldAssignment{
        .name = "squad", .value = std::make_unique<ExprNode>(ExprNode::Variant{std::move(call)}, SourceLocation{})});
    blueprint->traits.push_back(std::move(entry));

    DecoratedProgram program;
    program.pub_templates.insert("Probe");
    program.template_parameters["Probe"] = {};
    program.template_blueprints["Probe"] = blueprint;

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "library", build_dir));
    auto symbols = artifact.extract_pub_symbols(build_dir / "library.cmod");
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(symbols.has_value());
    const auto& loaded = symbols->templates.at("Probe").blueprint;
    REQUIRE(loaded != nullptr);
    const auto& loaded_call = std::get<CallExpr>(loaded->traits.at(0).assignments.at(0).value->expr);
    CHECK(loaded_call.resolved_struct_id == squad);
    CHECK(loaded_call.arg_names == std::vector<std::string>{"size", "lead"});
    CHECK(loaded_call.args.size() == 2);

    fs::remove_all(build_dir, ec);
}

static DecoratedProgram make_lifecycle_program(HandlerTriggerKind kind) {
    const auto rule = test_symbol(SymbolKind::Rule, "StartDying");
    const ResolvedHandlerTrigger trigger{.kind = kind, .symbol = test_symbol(SymbolKind::Trait, "Dying")};
    DecoratedProgram prog;
    InferredHandlerContract contract;
    contract.rule    = rule;
    contract.trigger = trigger;
    prog.handler_contracts.push_back(contract);
    prog.execution_graph.handlers.push_back(
        HandlerNode{.identity = HandlerIdentity{.rule = rule, .trigger = trigger}, .location = {"test.cactus", 3, 5}});
    return prog;
}

TEST_CASE("ModuleArtifact: lifecycle triggers round-trip", "[artifact][trait-lifecycle]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    for (const auto kind : {HandlerTriggerKind::TraitAdded, HandlerTriggerKind::TraitRemoved}) {
        const auto prog = make_lifecycle_program(kind);
        ErrorReporter errors;
        ModuleArtifact artifact(errors);
        REQUIRE(artifact.save(prog, "test", build_dir));
        std::string module_name;
        auto loaded = artifact.load(build_dir / "test.cmod", module_name);
        REQUIRE_FALSE(errors.has_errors());
        REQUIRE(loaded.has_value());
        REQUIRE(loaded->handler_contracts.size() == 1);
        CHECK(loaded->handler_contracts[0].trigger == prog.handler_contracts[0].trigger);
        REQUIRE(loaded->execution_graph.handlers.size() == 1);
        CHECK(loaded->execution_graph.handlers[0].identity == prog.execution_graph.handlers[0].identity);
        CHECK(loaded->execution_graph.handlers[0].identity.canonical_id() ==
              prog.execution_graph.handlers[0].identity.canonical_id());
    }

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: unknown trigger kind is rejected", "[artifact][trait-lifecycle]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(make_lifecycle_program(HandlerTriggerKind::TraitAdded), "added", build_dir));
    REQUIRE(artifact.save(make_lifecycle_program(HandlerTriggerKind::TraitRemoved), "removed", build_dir));
    const auto added   = read_file_bytes(build_dir / "added.cmod");
    const auto removed = read_file_bytes(build_dir / "removed.cmod");

    // The files differ only in the module name and the trigger-kind bytes; patch the kind bytes.
    auto corrupt           = removed;
    const auto added_kind  = static_cast<char>(HandlerTriggerKind::TraitAdded);
    const auto removed_kind = static_cast<char>(HandlerTriggerKind::TraitRemoved);
    REQUIRE(added.size() + 2 == removed.size());
    std::size_t patched = 0;
    for (std::size_t index = removed.size() - added.size(); index < removed.size(); ++index) {
        const auto added_byte = added[index - (removed.size() - added.size())];
        if (removed[index] == removed_kind && added_byte == added_kind) {
            corrupt[index] = static_cast<char>(0x7F);
            ++patched;
        }
    }
    REQUIRE(patched > 0);
    {
        std::ofstream out(build_dir / "removed.cmod", std::ios::binary | std::ios::trunc);
        out.write(corrupt.data(), static_cast<std::streamsize>(corrupt.size()));
    }

    std::string module_name;
    CHECK_FALSE(artifact.load(build_dir / "removed.cmod", module_name).has_value());
    REQUIRE(errors.has_errors());
    CHECK(errors.diagnostics().back().message.contains("malformed"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: artifact from before lifecycle triggers is rejected", "[artifact][trait-lifecycle]") {
    CHECK(ModuleArtifact::CURRENT_VERSION == 77);
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    fs::create_directories(build_dir);

    auto path = build_dir / "old.cmod";
    {
        std::ofstream out(path, std::ios::binary);
        out.write("CMOD", 4);
        const char previous_version = 19;
        out.write(&previous_version, 1);
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    std::string name;
    CHECK_FALSE(artifact.load(path, name).has_value());
    REQUIRE(errors.has_errors());
    CHECK(errors.diagnostics()[0].message.contains("incompatible module artifact version"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: rule group facts and group edges round-trip", "[artifact][rule-groups]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto solve = test_symbol(SymbolKind::Group, "solve");
    const auto tick  = test_symbol(SymbolKind::Phase, "tick");
    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Phase, .symbol = tick};
    const HandlerIdentity member{.rule = test_symbol(SymbolKind::Rule, "MoveAndSlide"), .trigger = trigger};
    const HandlerIdentity referrer{.rule = test_symbol(SymbolKind::Rule, "MovePlayer"), .trigger = trigger};
    const HandlerIdentity imported{.rule = make_symbol_id(SymbolKind::Rule, "other.lib", "Render"), .trigger = trigger};

    DecoratedProgram program;
    program.execution_graph.group_declarations.push_back(GroupDeclaration{
        .group = solve, .phase = tick, .is_pub = true, .location = SourceLocation{"lib.cactus", 3, 1}});
    program.execution_graph.group_declarations.push_back(
        GroupDeclaration{.group        = test_symbol(SymbolKind::Group, "hidden"),
                         .phase        = tick,
                         .is_pub       = false,
                         .after_groups = {solve}});
    program.execution_graph.handlers.push_back(HandlerNode{.identity = member, .group = solve});
    program.execution_graph.handlers.push_back(HandlerNode{.identity = referrer});
    program.execution_graph.group_orderings.push_back(GroupOrdering{.handler   = referrer,
                                                                    .group     = solve,
                                                                    .direction = GroupOrderingDirection::Before,
                                                                    .location  = SourceLocation{"lib.cactus", 7, 1}});
    program.execution_graph.schedule_edges.push_back(ScheduleEdge{.before      = referrer,
                                                                  .after       = member,
                                                                  .kind        = ScheduleEdgeKind::ExplicitGroup,
                                                                  .orientation = ScheduleEdgeOrientation::Explicit});
    program.execution_graph.schedule_edges.push_back(ScheduleEdge{.before      = referrer,
                                                                  .after       = imported,
                                                                  .kind        = ScheduleEdgeKind::ExplicitRule,
                                                                  .orientation = ScheduleEdgeOrientation::Explicit});
    program.execution_graph.module_imports.push_back(ModuleImport{.module = "runtime.lib", .imported = "std.core"});
    program.execution_graph.module_imports.push_back(ModuleImport{.module = "runtime.lib", .imported = "other.lib"});

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    const auto& graph = loaded->execution_graph;

    REQUIRE(graph.group_declarations.size() == 2);
    CHECK(graph.group_declarations[0].group == solve);
    CHECK(graph.group_declarations[0].phase == tick);
    CHECK(graph.group_declarations[0].is_pub);
    CHECK(graph.group_declarations[0].location.line == 3);
    CHECK_FALSE(graph.group_declarations[1].is_pub);
    CHECK(graph.group_declarations[0].after_groups.empty());
    CHECK(graph.group_declarations[1].after_groups == std::vector<SymbolId>{solve});
    REQUIRE(graph.handlers.size() == 2);
    CHECK(graph.handlers[0].group == solve);
    CHECK_FALSE(graph.handlers[1].group.has_value());
    REQUIRE(graph.group_orderings.size() == 1);
    CHECK(graph.group_orderings[0].handler == referrer);
    CHECK(graph.group_orderings[0].group == solve);
    CHECK(graph.group_orderings[0].direction == GroupOrderingDirection::Before);
    CHECK(graph.group_orderings[0].location.line == 7);
    REQUIRE(graph.schedule_edges.size() == 2);
    CHECK(graph.schedule_edges[0].kind == ScheduleEdgeKind::ExplicitGroup);
    CHECK(graph.schedule_edges[1].kind == ScheduleEdgeKind::ExplicitRule);
    CHECK(graph.schedule_edges[1].before == referrer);
    CHECK(graph.schedule_edges[1].after == imported);
    CHECK(graph.module_imports == std::vector<ModuleImport>{{.module = "runtime.lib", .imported = "std.core"},
                                                            {.module = "runtime.lib", .imported = "other.lib"}});

    const auto symbols = artifact.extract_pub_symbols(build_dir / "runtime.lib.cmod");
    REQUIRE(symbols.has_value());
    REQUIRE(symbols->groups.size() == 2);
    CHECK(symbols->groups.at("solve").is_pub);
    CHECK_FALSE(symbols->groups.at("hidden").is_pub);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: unknown group ordering direction is malformed", "[artifact][rule-groups]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const ResolvedHandlerTrigger trigger{.kind   = HandlerTriggerKind::Phase,
                                         .symbol = test_symbol(SymbolKind::Phase, "tick")};
    DecoratedProgram program;
    program.execution_graph.group_orderings.push_back(
        GroupOrdering{.handler   = {.rule = test_symbol(SymbolKind::Rule, "MovePlayer"), .trigger = trigger},
                      .group     = test_symbol(SymbolKind::Group, "solve"),
                      .direction = static_cast<GroupOrderingDirection>(0x7F),
                      .location  = {}});

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    CHECK_FALSE(artifact.load(build_dir / "runtime.lib.cmod", module_name).has_value());
    REQUIRE(errors.has_errors());
    CHECK(errors.diagnostics().back().message.contains("malformed"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: artifact from before rule groups is rejected", "[artifact][rule-groups]") {
    CHECK(ModuleArtifact::CURRENT_VERSION == 77);
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    fs::create_directories(build_dir);

    auto path = build_dir / "old.cmod";
    {
        std::ofstream out(path, std::ios::binary);
        out.write("CMOD", 4);
        const char previous_version = 21;
        out.write(&previous_version, 1);
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    std::string name;
    CHECK_FALSE(artifact.load(path, name).has_value());
    REQUIRE(errors.has_errors());
    CHECK(errors.diagnostics()[0].message.contains("incompatible module artifact version"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: artifact from before named-entity access is rejected", "[artifact][named-entity]") {
    CHECK(ModuleArtifact::CURRENT_VERSION == 77);
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    fs::create_directories(build_dir);

    auto path = build_dir / "unnamed.cmod";
    {
        std::ofstream out(path, std::ios::binary);
        out.write("CMOD", 4);
        const char previous_version = 18;
        out.write(&previous_version, 1);
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    std::string name;
    CHECK_FALSE(artifact.load(path, name).has_value());
    CHECK(errors.has_errors());

    fs::remove_all(build_dir, ec);
}

namespace {

DecoratedProgram analyze_module_source(const std::string& source, ErrorReporter& errors, const ModuleImports& imports) {
    Lexer lexer(source, "module.cactus", errors);
    Parser parser(lexer.tokenize(), errors);
    static std::vector<std::unique_ptr<ProgramNode>> programs;  // codegen-facing views point into the AST
    programs.push_back(std::make_unique<ProgramNode>(parser.parse_program()));
    SemanticAnalyzer analyzer(errors);
    return analyzer.analyze(*programs.back(), imports);
}

}  // namespace

TEST_CASE("ModuleArtifact: a pub state round-trips and resolves from another module", "[artifact][exclusive-states]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    const auto library = analyze_module_source(
        "module enemies\n"
        "pub state Mode:\n"
        "    Idle\n"
        "    Chasing:\n"
        "        var target: entity_id\n"
        "    Dying final:\n"
        "        var elapsed: float = 0.0\n",
        errors,
        {});
    REQUIRE_FALSE(errors.has_errors());
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(library, "enemies", build_dir));

    std::string module_name;
    const auto loaded = artifact.load(build_dir / "enemies.cmod", module_name);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->states.contains("Mode"));
    const auto& mode = loaded->states.at("Mode");
    CHECK(mode.is_pub);
    CHECK(mode.symbol_id == make_symbol_id(SymbolKind::State, "enemies", "Mode"));
    REQUIRE(mode.variants.size() == 3);
    CHECK(mode.variants[1].name == "Chasing");
    CHECK_FALSE(mode.variants[1].is_final);
    CHECK(mode.variants[2].is_final);
    REQUIRE(loaded->traits.contains("Mode.Chasing"));
    CHECK(loaded->traits.at("Mode.Chasing").fields.size() == 1);
    CHECK(loaded->traits.at("Mode.Chasing").state == mode.symbol_id);
    CHECK(loaded->traits.at("Mode").is_state_slot());

    const auto symbols = artifact.extract_pub_symbols(build_dir / "enemies.cmod");
    REQUIRE(symbols.has_value());
    REQUIRE(symbols->states.contains("Mode"));
    CHECK(symbols->traits.contains("Mode.Dying"));

    const auto direct = ModuleArtifact::extract_pub_symbols("enemies", library);
    REQUIRE(direct.states.contains("Mode"));
    CHECK(direct.states.at("Mode").symbol_id == symbols->states.at("Mode").symbol_id);
    CHECK(direct.states.at("Mode").variants.size() == symbols->states.at("Mode").variants.size());
    CHECK(direct.traits.at("Mode.Chasing").state == symbols->traits.at("Mode.Chasing").state);

    ModuleImports imports;
    imports.add("en", direct);
    const auto game = analyze_module_source(
        "module game\n"
        "use enemies as en\n"
        "extern event frame:\n"
        "    dt: float\n"
        "phase tick:\n"
        "    from:\n"
        "        frame\n"
        "trait Log:\n"
        "    var n: int = 0\n"
        "rule Inspect:\n"
        "    each:\n"
        "        en.Mode as m\n"
        "        Log as log\n"
        "    on tick:\n"
        "        match m:\n"
        "            en.Mode.Chasing as c =>\n"
        "                log.n = 1\n"
        "            _ =>\n"
        "                add en.Mode.Dying\n",
        errors,
        imports);
    INFO((errors.diagnostics().empty() ? std::string{} : errors.diagnostics().front().message));
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(game.handler_contracts.size() == 1);
    const auto& contract = game.handler_contracts[0];
    CHECK(std::ranges::contains(contract.selection, make_symbol_id(SymbolKind::Trait, "enemies", "Mode")));
    CHECK(contract.writes.contains(make_symbol_id(SymbolKind::Trait, "enemies", "Mode.Dying")));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: state arrows and variant locations round-trip", "[artifact][exclusive-states]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    const auto library = analyze_module_source(
        "module enemies\n"
        "pub state Mode:\n"
        "    Idle -> Chasing, Dying\n"
        "    Chasing -> Idle:\n"
        "        var target: entity_id\n"
        "    Dying final\n",
        errors,
        {});
    REQUIRE_FALSE(errors.has_errors());
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(library, "enemies", build_dir));
    std::string module_name;
    const auto loaded  = artifact.load(build_dir / "enemies.cmod", module_name);
    const auto symbols = artifact.extract_pub_symbols(build_dir / "enemies.cmod");
    REQUIRE(loaded.has_value());
    REQUIRE(symbols.has_value());
    for (const auto* mode : {&loaded->states.at("Mode"), &symbols->states.at("Mode")}) {
        CHECK(mode->has_arrows());
        REQUIRE(mode->variants.size() == 3);
        const auto& idle = mode->variants[0];
        CHECK(idle.location.line == 3);
        REQUIRE(idle.exits.size() == 2);
        CHECK(idle.exits[0].variant == "Chasing");
        CHECK(idle.exits[1].variant == "Dying");
        CHECK(idle.exits[1].location.line == 3);
        CHECK(idle.exits[1].location.column > idle.exits[0].location.column);
        CHECK(mode->variants[1].exits == std::vector<StateExit>{library.states.at("Mode").variants[1].exits});
        CHECK(mode->variants[2].exits.empty());
    }
    CHECK(ModuleArtifact::CURRENT_VERSION == 77);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: whether a trait is single round-trips", "[artifact][single-traits]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    const auto library = analyze_module_source(
        "module world\n"
        "pub single trait Terrain:\n"
        "    var size: int = 1\n"
        "pub trait Rock\n",
        errors,
        {});
    REQUIRE_FALSE(errors.has_errors());
    CHECK(library.traits.at("Terrain").is_single);
    CHECK_FALSE(library.traits.at("Rock").is_single);
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(library, "world", build_dir));
    std::string module_name;
    const auto loaded  = artifact.load(build_dir / "world.cmod", module_name);
    const auto symbols = artifact.extract_pub_symbols(build_dir / "world.cmod");
    REQUIRE(loaded.has_value());
    REQUIRE(symbols.has_value());
    CHECK(loaded->traits.at("Terrain").is_single);
    CHECK_FALSE(loaded->traits.at("Rock").is_single);
    CHECK(symbols->traits.at("Terrain").is_single);
    CHECK(ModuleArtifact::CURRENT_VERSION == 77);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: the sources of a state add round-trip", "[artifact][exclusive-states]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto tick    = test_symbol(SymbolKind::Event, "tick");
    const auto host    = test_symbol(SymbolKind::Rule, "Chase");
    const auto chasing = test_symbol(SymbolKind::Trait, "Mode.Chasing");
    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Event, .symbol = tick};
    const std::vector<InferredHandlerCommand> commands{
        {.kind    = HandlerCommandKind::Add,
         .target  = chasing,
         .patched = FieldAccess{},
         .entities = {EntityTarget{.kind = EntityTargetKind::Self}},
         .sources = {TransitionSource{.variant = "Idle", .location = SourceLocation{"game.cactus", 7, 9}},
                     TransitionSource{.variant = "Attacking", .location = SourceLocation{"game.cactus", 11, 13}}}}};

    InferredHandlerContract inferred;
    inferred.rule     = host;
    inferred.trigger  = trigger;
    inferred.commands = commands;
    DecoratedProgram program;
    program.handler_contracts.push_back(inferred);
    program.execution_graph.handlers.push_back(
        HandlerNode{.identity = {.rule = host, .trigger = trigger},
                    .contract = static_cast<const HandlerContract&>(inferred)});

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "runtime.lib.cmod", module_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    CHECK(loaded->handler_contracts.front().commands == commands);
    CHECK(loaded->execution_graph.handlers.front().contract.commands == commands);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: compact relations and contracts preserve canonical linked data", "[artifact][concise]") {
    const std::string prelude   = R"(module notation
pub extern event tick
pub event Hit
pub trait Body:
    var total: int = 0
pub trait Zone
entity Player:
    Body
entity Area:
    Zone
rule Input:
    on tick:
        return
)";
    const std::string compact   = R"(rule Totals:
    pairs:
        body: Body
        zone: Zone
    after: Input
    where: body != zone, true
    reduce per body:
        n = count()
    order by: n desc
    limit: 2
    on tick:
        body[Body].total = n
extern rule Native:
    each: Body
    on tick:
        after: Totals/on tick
        reads: Zone
        emits: Hit
        commands: destroy, add Zone
        effects: physics
)";
    const std::string legacy    = R"(rule Totals:
    pairs:
        body:
            Body
        zone:
            Zone
    after:
        Input
    where:
        body != zone
        true
    reduce per body:
        n = count()
    order by:
        n desc
    limit: 2
    on tick:
        body[Body].total = n
extern rule Native:
    each:
        Body
    on tick:
        after:
            Totals/on tick
        reads:
            Zone
        emits:
            Hit
        commands:
            destroy
            add Zone
        effects:
            physics
)";
    const auto compile_and_link = [&prelude](const std::string& rules, const std::string& directory) {
        ErrorReporter errors;
        Lexer lexer(prelude + rules, "notation.cactus", errors);
        auto tokens = lexer.tokenize();
        for (auto& token : tokens) {
            token.location = SourceLocation{"notation.cactus", 1, 1};
        }
        Parser parser(std::move(tokens), errors);
        auto ast = parser.parse_program();
        REQUIRE_FALSE(errors.has_errors());
        SemanticAnalyzer analyzer(errors);
        auto program = analyzer.analyze(ast);
        INFO((errors.diagnostics().empty() ? "no diagnostics" : errors.diagnostics().front().message));
        REQUIRE_FALSE(errors.has_errors());
        const auto path = test_build_dir() / directory;
        ModuleArtifact artifact(errors);
        REQUIRE(artifact.save(program, "notation", path));
        ProgramLinker linker(errors);
        const auto linked = linker.link({path / "notation.cmod"});
        INFO((errors.diagnostics().empty() ? "no diagnostics" : errors.diagnostics().back().message));
        REQUIRE(linked.has_value());
        REQUIRE_FALSE(errors.has_errors());
        REQUIRE(artifact.save(*linked, "notation", path / "linked"));
        std::ifstream input(path / "linked" / "notation.cmod", std::ios::binary);
        REQUIRE(input.good());
        const std::string bytes(std::istreambuf_iterator<char>(input), {});
        input.close();
        fs::remove(path / "linked" / "notation.cmod");
        fs::remove(path / "linked");
        fs::remove(path / "notation.cmod");
        fs::remove(path);
        return bytes;
    };
    CHECK(compile_and_link(compact, "concise") == compile_and_link(legacy, "legacy"));
}

// ── Bracketed trait access (module-artifact) ────────────────────────────────

static DecoratedProgram bracketed_access_program(ProgramNode& ast, ErrorReporter& errors) {
    Lexer lexer(R"(module library
event tick
pub trait Match:
    var over: bool = false
    var score: int = 0
pub trait Place:
    var position: vec3 = vec3(0.0, 0.0, 0.0)
pub trait Probe:
    var range: float = 1.0
pub entity Game:
    Match
rule Score:
    when:
        not Game[Match].over
    on tick:
        Game[Match].score += 1
rule Near:
    pairs:
        body:
            library.Place
            Probe as probe
        wall:
            Place as pose
    where:
        body[library.Place].position.x < pose.position.x
    on tick:
        let reach = probe.range
)",
                "library.cactus",
                errors);
    Parser parser(lexer.tokenize(), errors);
    ast = parser.parse_program();
    SemanticAnalyzer analyzer(errors);
    return analyzer.analyze(ast);
}

TEST_CASE("ModuleArtifact: bracketed trait access contracts round-trip", "[artifact][trait-access]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    ProgramNode ast;
    const auto program = bracketed_access_program(ast, errors);
    for (const auto& diagnostic : errors.diagnostics()) {
        INFO(diagnostic.message);
    }
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(program.handler_contracts.size() == 2);

    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "library", build_dir));
    std::string module_name;
    const auto loaded = artifact.load(build_dir / "library.cmod", module_name);
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->handler_contracts.size() == 2);

    const auto contract_of = [](const DecoratedProgram& decorated, const std::string& rule) {
        const auto found = std::ranges::find_if(decorated.handler_contracts,
                                                [&](const auto& contract) { return contract.rule.local_name == rule; });
        REQUIRE(found != decorated.handler_contracts.end());
        return *found;
    };
    const auto game  = make_symbol_id(SymbolKind::Entity, "library", "Game");
    const auto match = make_symbol_id(SymbolKind::Trait, "library", "Match");
    const auto score = contract_of(*loaded, "Score");
    CHECK(score.named_reads.at(game).at(match) == FieldAccess{.all = false, .fields = {"over", "score"}});
    CHECK(score.named_writes.at(game).at(match) == FieldAccess{.all = false, .fields = {"score"}});
    CHECK(score.named_requirements == std::vector<NamedRequirement>{{.entity = game, .trait = match}});

    const auto place = make_symbol_id(SymbolKind::Trait, "library", "Place");
    const auto probe = make_symbol_id(SymbolKind::Trait, "library", "Probe");
    const auto near  = contract_of(*loaded, "Near");
    CHECK(near.bound_reads == contract_of(program, "Near").bound_reads);
    for (const BoundTraitAccess& expected : {BoundTraitAccess{.binding_index = 0, .trait = place},
                                            BoundTraitAccess{.binding_index = 0, .trait = probe},
                                            BoundTraitAccess{.binding_index = 1, .trait = place}}) {
        CHECK(std::ranges::find(near.bound_reads, expected) != near.bound_reads.end());
    }

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: a trait access expression round-trips", "[artifact][trait-access]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto game  = make_symbol_id(SymbolKind::Entity, "library", "Game");
    const auto match = make_symbol_id(SymbolKind::Trait, "library", "Match");
    auto blueprint   = std::make_shared<TemplateNode>();
    blueprint->name  = "Probe";
    auto access      = std::make_unique<ExprNode>(
        ExprNode::Variant{TraitAccessExpr{
            .object = std::make_unique<ExprNode>(ExprNode::Variant{IdentExpr{.name = "Game"}}, SourceLocation{}),
            .trait_name         = "Match",
            .resolved_trait_id  = match,
            .resolved_entity_id = game,
            .pair_binding_index = 1}},
        SourceLocation{});
    auto field = std::make_unique<ExprNode>(
        ExprNode::Variant{MemberExpr{.object = std::move(access), .member = "score"}}, SourceLocation{});
    ArchetypeTraitEntry entry{.trait_name = "Rival"};
    entry.assignments.push_back(FieldAssignment{.name = "named", .value = std::move(field)});
    blueprint->traits.push_back(std::move(entry));

    DecoratedProgram program;
    program.pub_templates.insert("Probe");
    program.template_parameters["Probe"] = {};
    program.template_blueprints["Probe"] = blueprint;

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "library", build_dir));
    auto symbols = artifact.extract_pub_symbols(build_dir / "library.cmod");
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(symbols.has_value());
    const auto& loaded = symbols->templates.at("Probe").blueprint;
    REQUIRE(loaded != nullptr);
    const auto& member = std::get<MemberExpr>(loaded->traits.at(0).assignments.at(0).value->expr);
    CHECK(member.member == "score");
    const auto& loaded_access = std::get<TraitAccessExpr>(member.object->expr);
    CHECK(loaded_access.trait_name == "Match");
    CHECK(loaded_access.resolved_trait_id == match);
    CHECK(loaded_access.resolved_entity_id == game);
    CHECK(loaded_access.pair_binding_index == std::optional<std::size_t>{1});
    CHECK(std::get<IdentExpr>(loaded_access.object->expr).name == "Game");

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: artifact from before bracketed trait access is rejected", "[artifact][trait-access]") {
    CHECK(ModuleArtifact::CURRENT_VERSION == 77);
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    fs::create_directories(build_dir);

    auto path = build_dir / "old.cmod";
    {
        std::ofstream out(path, std::ios::binary);
        out.write("CMOD", 4);
        const char previous_version = 28;
        out.write(&previous_version, 1);
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    std::string name;
    CHECK_FALSE(artifact.load(path, name).has_value());
    REQUIRE(errors.has_errors());
    CHECK(errors.diagnostics()[0].message.contains("incompatible module artifact version"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: arithmetic operand marks round-trip", "[artifact][numeric-semantics]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const auto literal = [](const std::string& value) {
        return std::make_unique<ExprNode>(
            ExprNode::Variant{LiteralExpr{.kind = LiteralExpr::Kind::Int, .value = value}}, SourceLocation{});
    };
    auto negated = std::make_unique<ExprNode>(
        ExprNode::Variant{UnaryExpr{.op = "-", .operand = literal("7"), .operands = ArithmeticOperands::Int}}, SourceLocation{});
    auto quotient = std::make_unique<ExprNode>(
        ExprNode::Variant{
            BinaryExpr{.op = "/", .left = std::move(negated), .right = literal("2"), .operands = ArithmeticOperands::Other}},
        SourceLocation{});
    auto blueprint  = std::make_shared<TemplateNode>();
    blueprint->name = "Probe";
    ArchetypeTraitEntry entry{.trait_name = "Cell"};
    entry.assignments.push_back(FieldAssignment{.name = "n", .value = std::move(quotient)});
    blueprint->traits.push_back(std::move(entry));

    DecoratedProgram program;
    program.pub_templates.insert("Probe");
    program.template_parameters["Probe"] = {};
    program.template_blueprints["Probe"] = blueprint;

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "library", build_dir));
    auto symbols = artifact.extract_pub_symbols(build_dir / "library.cmod");
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(symbols.has_value());
    const auto& loaded = symbols->templates.at("Probe").blueprint;
    REQUIRE(loaded != nullptr);
    const auto& binary = std::get<BinaryExpr>(loaded->traits.at(0).assignments.at(0).value->expr);
    CHECK(binary.operands == ArithmeticOperands::Other);
    CHECK(std::get<UnaryExpr>(binary.left->expr).operands == ArithmeticOperands::Int);

    fs::remove_all(build_dir, ec);
}
TEST_CASE("ModuleArtifact: an edge with the removed declaration-order reason is rejected",
          "[artifact][handler-execution-graph]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    const ResolvedHandlerTrigger trigger{.kind = HandlerTriggerKind::Event, .symbol = test_symbol(SymbolKind::Event, "tick")};
    DecoratedProgram program;
    program.execution_graph.schedule_edges.push_back(
        ScheduleEdge{.before      = HandlerIdentity{.rule = test_symbol(SymbolKind::Rule, "A"), .trigger = trigger},
                     .after       = HandlerIdentity{.rule = test_symbol(SymbolKind::Rule, "B"), .trigger = trigger},
                     .kind        = ScheduleEdgeKind::DataConflict,
                     .orientation = static_cast<ScheduleEdgeOrientation>(2)});

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "runtime.lib", build_dir));
    std::string module_name;
    CHECK_FALSE(artifact.load(build_dir / "runtime.lib.cmod", module_name).has_value());

    fs::remove_all(build_dir, ec);
}
TEST_CASE("ModuleArtifact: a pub relation round-trips and resolves from another module", "[artifact][relations]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    const auto library = analyze_module_source(
        "module crew\n"
        "pub trait Robot\n"
        "pub trait Task\n"
        "pub relation Claim:\n"
        "    from: Robot one\n"
        "    to: Task\n"
        "    let score: int = 3\n"
        "relation Hidden:\n"
        "    from: Robot\n"
        "    to: Task\n",
        errors,
        {});
    INFO((errors.diagnostics().empty() ? std::string{} : errors.diagnostics().front().message));
    REQUIRE_FALSE(errors.has_errors());
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(library, "crew", build_dir));

    std::string module_name;
    const auto loaded = artifact.load(build_dir / "crew.cmod", module_name);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->relations.contains("Claim"));
    const auto& claim = loaded->relations.at("Claim");
    CHECK(claim.is_pub);
    CHECK(claim.symbol_id == make_symbol_id(SymbolKind::Relation, "crew", "Claim"));
    CHECK(claim.from.trait == make_symbol_id(SymbolKind::Trait, "crew", "Robot"));
    CHECK(claim.from.one);
    CHECK(claim.to.trait == make_symbol_id(SymbolKind::Trait, "crew", "Task"));
    CHECK_FALSE(claim.to.one);
    REQUIRE(claim.fields.size() == 1);
    CHECK(claim.fields[0].name == "score");
    CHECK(claim.fields[0].has_default);

    const auto symbols = artifact.extract_pub_symbols(build_dir / "crew.cmod");
    REQUIRE(symbols.has_value());
    CHECK(symbols->relations.contains("Claim"));
    CHECK_FALSE(symbols->relations.contains("Hidden"));

    ModuleImports imports;
    imports.add("cr", *symbols);
    const auto game = analyze_module_source(
        "module game\n"
        "use crew as cr\n"
        "relation Watch:\n"
        "    from: cr.Robot\n"
        "    to: cr.Task\n",
        errors,
        imports);
    INFO((errors.diagnostics().empty() ? std::string{} : errors.diagnostics().front().message));
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(game.relations.contains("Watch"));
    CHECK(game.relations.at("Watch").from.trait == make_symbol_id(SymbolKind::Trait, "crew", "Robot"));

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: an imported relation's keeper round-trips", "[artifact][relations]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    DecoratedProgram program;
    program.module_name                          = "game";
    program.imported_keepers["vis.Hidden"]       = make_symbol_id(SymbolKind::Rule, "game", "HideAll");
    program.imported_keepers["vis.OtherHidden"]  = make_symbol_id(SymbolKind::Rule, "game", "HideMore");
    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "game", build_dir));

    std::string module_name;
    const auto loaded = artifact.load(build_dir / "game.cmod", module_name);
    REQUIRE(loaded.has_value());
    CHECK(loaded->imported_keepers == program.imported_keepers);
    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: a pub derived relation round-trips its derivation", "[artifact][relations][derived]") {
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);

    ErrorReporter errors;
    const auto library = analyze_module_source(
        "module nav\n"
        "pub trait Tile\n"
        "pub relation Step:\n"
        "    from: Tile\n"
        "    to: Tile\n"
        "    let cost: int = 1\n"
        "pub relation Route = shortest(Step, by = cost)\n",
        errors,
        {});
    INFO((errors.diagnostics().empty() ? std::string{} : errors.diagnostics().front().message));
    REQUIRE_FALSE(errors.has_errors());
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(library, "nav", build_dir));

    std::string module_name;
    const auto loaded = artifact.load(build_dir / "nav.cmod", module_name);
    REQUIRE(loaded.has_value());
    const auto& route = loaded->relations.at("Route");
    REQUIRE(route.derivation.has_value());
    CHECK(route.derivation->kind == DerivationKind::Shortest);
    CHECK(route.derivation->source == make_symbol_id(SymbolKind::Relation, "nav", "Step"));
    CHECK(route.derivation->cost_field == "cost");
    CHECK(route.fields.size() == 2);
    CHECK_FALSE(loaded->relations.at("Step").derivation.has_value());

    const auto symbols = artifact.extract_pub_symbols(build_dir / "nav.cmod");
    REQUIRE(symbols.has_value());
    ModuleImports imports;
    imports.add("nv", *symbols);
    const auto game = analyze_module_source(
        "module game\n"
        "use nav as nv\n"
        "relation Far = closure(nv.Route)\n",
        errors,
        imports);
    INFO((errors.diagnostics().empty() ? std::string{} : errors.diagnostics().front().message));
    REQUIRE_FALSE(errors.has_errors());
    const auto& far = game.relations.at("Far");
    CHECK(far.derivation->source == make_symbol_id(SymbolKind::Relation, "nav", "Route"));
    CHECK(far.from.trait == make_symbol_id(SymbolKind::Trait, "nav", "Tile"));

    fs::remove_all(build_dir, ec);
}

namespace {

struct CompiledModule {
    std::unique_ptr<ProgramNode> ast;
    DecoratedProgram program;
};

CompiledModule analyze_module(const std::string& source, const std::string& file, ErrorReporter& errors,
                              const ModuleImports& imports = {}) {
    Lexer lexer(source, file, errors);
    Parser parser(lexer.tokenize(), errors);
    CompiledModule compiled{.ast = std::make_unique<ProgramNode>(parser.parse_program()), .program = {}};
    SemanticAnalyzer analyzer(errors);
    compiled.program = analyzer.analyze(*compiled.ast, imports);
    return compiled;
}

const std::string kCameraModule = R"(module cam
pub trait CameraView:
    var forward: vec3 = vec3(0.0, 0.0, 1.0)
    var rect_size: vec2 = vec2(1.0, 1.0)
    var fov: float = 1.0
pub func has_area(camera: CameraView) bool:
    return camera.rect_size.x > 0.0
pub func depth(camera: CameraView, point: vec3) float:
    if has_area(camera):
        return camera.forward.z * point.z
    return 0.0
)";

FieldAccess camera_view_reads(const ImportedSymbols& cam) {
    ModuleImports imports;
    imports.add("cam", cam);
    ErrorReporter errors;
    const auto compiled = analyze_module(R"(module game
use cam
extern event frame:
    dt: float
rule Probe:
    each:
        cam.CameraView as cv
    where:
        cam.depth(cv, vec3(0.0, 0.0, 1.0)) > 0.0
    on frame:
        let n = 1
)",
                                        "game.cactus", errors, imports);
    INFO((errors.diagnostics().empty() ? std::string() : errors.diagnostics().front().message));
    REQUIRE_FALSE(errors.has_errors());
    REQUIRE(compiled.program.handler_contracts.size() == 1);
    const auto& reads = compiled.program.handler_contracts.front().read_fields;
    const auto found  = std::ranges::find_if(reads, [](const auto& entry) { return entry.first.local_name == "CameraView"; });
    REQUIRE(found != reads.end());
    return found->second;
}

}  // namespace

TEST_CASE("ModuleArtifact: trait parameters and their reads round-trip", "[artifact][trait-parameters]") {
    ErrorReporter errors;
    const auto compiled = analyze_module(kCameraModule, "cam.cactus", errors);
    const auto& program = compiled.program;
    REQUIRE_FALSE(errors.has_errors());
    const std::set<std::string> expected{"forward", "rect_size"};
    REQUIRE(program.funcs.at("depth").params.at(0).reads.fields == expected);

    const auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(program, "cam", build_dir));
    auto symbols = artifact.extract_pub_symbols(build_dir / ModuleArtifact::artifact_filename("cam"));
    REQUIRE(symbols.has_value());
    const auto& param = symbols->funcs.at("depth").params.at(0);
    CHECK(param.type.kind == TypeKind::TraitRef);
    REQUIRE(param.type.symbol_id.has_value());
    CHECK(param.type.symbol_id->local_name == "CameraView");
    CHECK(param.reads.fields == expected);
    CHECK_FALSE(param.reads.all);

    ImportedSymbols from_source;
    from_source.module_name          = "cam";
    from_source.traits["CameraView"] = program.traits.at("CameraView");
    from_source.funcs["depth"]       = program.funcs.at("depth");
    from_source.funcs["has_area"]    = program.funcs.at("has_area");
    const auto source_reads   = camera_view_reads(from_source);
    const auto artifact_reads = camera_view_reads(*symbols);
    CHECK(source_reads.fields == expected);
    CHECK(artifact_reads == source_reads);

    fs::remove_all(build_dir, ec);
}

TEST_CASE("ModuleArtifact: an artifact from before trait parameters is rejected", "[artifact][trait-parameters]") {
    CHECK(ModuleArtifact::CURRENT_VERSION == 77);
    auto build_dir = test_build_dir();
    std::error_code ec;
    fs::remove_all(build_dir, ec);
    fs::create_directories(build_dir);

    auto path = build_dir / "before-trait-parameters.cmod";
    {
        std::ofstream out(path, std::ios::binary);
        out.write("CMOD", 4);
        const char previous_version = 43;
        out.write(&previous_version, 1);
    }

    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    std::string name;
    CHECK_FALSE(artifact.load(path, name).has_value());
    REQUIRE(errors.has_errors());
    CHECK(errors.diagnostics()[0].message.contains("incompatible module artifact version"));

    fs::remove_all(build_dir, ec);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity,bugprone-unchecked-optional-access)
