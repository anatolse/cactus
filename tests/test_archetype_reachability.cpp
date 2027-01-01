// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity,bugprone-unchecked-optional-access)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "common/error_reporter.hpp"
#include "frontend/archetype_reachability.hpp"
#include "frontend/lexer.hpp"
#include "frontend/module_artifact.hpp"
#include "frontend/parser.hpp"
#include "frontend/program_linker.hpp"
#include "frontend/self_command_order.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <map>
#include <set>

using namespace cactus;
namespace fs = std::filesystem;

namespace {

const std::string kPrelude =
    "extern event frame:\n"
    "    dt: float\n"
    "phase tick:\n"
    "    from:\n"
    "        frame\n"
    "trait Parent:\n"
    "    var parent: entity_id\n"
    "trait Position:\n"
    "    var x: float = 0.0\n"
    "trait Health:\n"
    "    var hp: int = 10\n"
    "trait Link:\n"
    "    var target: entity_id\n"
    "trait Stats:\n"
    "    var n: int = 0\n"
    "trait Body\n"
    "trait Crate\n"
    "trait Dying\n"
    "trait Broken\n"
    "trait Frozen\n"
    "trait Flash\n"
    "trait Selected\n"
    "state Door:\n"
    "    Closed\n"
    "    Open\n"
    "event Exploded\n";

using TraitNames = std::set<std::string>;

TraitNames names_of(const std::vector<SymbolId>& traits) {
    TraitNames names;
    for (const auto& trait : traits) {
        names.insert(trait.local_name);
    }
    return names;
}

struct Analysis {
    std::unique_ptr<ProgramNode> ast;
    DecoratedProgram program;
    std::vector<Diagnostic> diagnostics;

    [[nodiscard]] bool has(const std::string& text) const {
        return std::ranges::any_of(diagnostics, [&](const Diagnostic& d) {
            return d.level == DiagnosticLevel::Error && d.message.contains(text);
        });
    }
    [[nodiscard]] std::size_t never_destroyed(const std::string& template_name,
                                              const std::string& module = "game") const {
        const auto text = "'" + module + "." + template_name + "' is spawned repeatedly and never destroyed";
        return static_cast<std::size_t>(std::ranges::count_if(diagnostics, [&](const Diagnostic& d) {
            return d.level == DiagnosticLevel::Warning && d.message.contains(text);
        }));
    }
    [[nodiscard]] std::size_t error_count() const {
        return static_cast<std::size_t>(std::ranges::count_if(
            diagnostics, [](const Diagnostic& d) { return d.level == DiagnosticLevel::Error; }));
    }
    [[nodiscard]] std::set<TraitNames> sets() const {
        std::set<TraitNames> result;
        for (const auto& set : program.reachability.trait_sets) {
            result.insert(names_of(set.traits));
        }
        return result;
    }
    // The free traits of every exported trait set that carries `trait`.
    [[nodiscard]] std::set<TraitNames> free_where(const std::string& trait) const {
        std::set<TraitNames> result;
        for (const auto& set : program.reachability.trait_sets) {
            if (names_of(set.traits).contains(trait)) {
                result.insert(names_of(set.free));
            }
        }
        return result;
    }
    // Origins, by canonical node string, whose trait sets carry `trait`.
    [[nodiscard]] std::set<std::string> origins_with(const std::string& trait) const {
        std::set<std::string> result;
        for (const auto& origin : program.reachability.origins) {
            if (std::ranges::any_of(origin.trait_sets,
                                    [&](const ReachableTraitSet& set) { return names_of(set.traits).contains(trait); })) {
                result.insert(canonical_node_string(origin.node));
            }
        }
        return result;
    }
    [[nodiscard]] std::set<std::string> widened_origins() const {
        std::set<std::string> result;
        for (const auto& widened : program.reachability.widened_traits) {
            result.insert(canonical_node_string(widened.origin));
        }
        return result;
    }
    [[nodiscard]] TraitNames free_traits() const {
        TraitNames names;
        for (const auto& trait : program.reachability.free_traits) {
            names.insert(trait.local_name);
        }
        return names;
    }
    [[nodiscard]] bool reachable(const std::string& rule) const {
        return std::ranges::none_of(program.reachability.unreachable_handlers,
                                    [&](const HandlerIdentity& handler) { return handler.rule.local_name == rule; });
    }
    [[nodiscard]] std::set<TraitNames> origin_sets(const std::string& node) const {
        std::set<TraitNames> result;
        for (const auto& origin : program.reachability.origins) {
            if (canonical_node_string(origin.node) != node) {
                continue;
            }
            for (const auto& set : origin.trait_sets) {
                result.insert(names_of(set.traits));
            }
        }
        return result;
    }
    [[nodiscard]] std::string describe() const {
        std::string text;
        for (const auto& d : diagnostics) {
            text += std::to_string(d.location.line) + ": " + d.message + "\n";
        }
        return text;
    }
};

// Analyzes one module and runs the pass on it, as a single-module build does.
Analysis analyze(const std::string& body, const std::string& module = "game", const ReachabilityOptions& options = {}) {
    Analysis analysis;
    ErrorReporter errors;
    Lexer lexer("module " + module + "\n" + kPrelude + body, module + ".cactus", errors);
    Parser parser(lexer.tokenize(), errors);
    analysis.ast = std::make_unique<ProgramNode>(parser.parse_program());
    REQUIRE_FALSE(errors.has_errors());
    SemanticAnalyzer analyzer(errors);
    analysis.program = analyzer.analyze(*analysis.ast);
    INFO((errors.diagnostics().empty() ? std::string{} : errors.diagnostics().front().message));
    REQUIRE_FALSE(errors.has_errors());
    resolve_self_command_order(analysis.program);
    derive_archetype_reachability(analysis.program, errors, options);
    analysis.diagnostics = errors.diagnostics();
    return analysis;
}

class ModuleSet {
public:
    explicit ModuleSet(fs::path build_dir) : build_dir_(std::move(build_dir)) {
        std::error_code ec;
        fs::remove_all(build_dir_, ec);
    }
    ModuleSet(const ModuleSet&)            = delete;
    ModuleSet& operator=(const ModuleSet&) = delete;
    ModuleSet(ModuleSet&&)                 = delete;
    ModuleSet& operator=(ModuleSet&&)      = delete;
    ~ModuleSet() {
        std::error_code ec;
        fs::remove_all(build_dir_, ec);
    }

    void compile(const std::string& module, const std::vector<std::string>& uses, const std::string& source) {
        ModuleImports imports;
        for (const auto& used : uses) {
            ErrorReporter errors;
            ModuleArtifact artifact(errors);
            auto symbols = artifact.extract_pub_symbols(artifacts_.at(used));
            REQUIRE(symbols.has_value());
            imports.add(used, std::move(*symbols));
        }
        ErrorReporter errors;
        Lexer lexer(source, module + ".cactus", errors);
        Parser parser(lexer.tokenize(), errors);
        asts_.push_back(std::make_unique<ProgramNode>(parser.parse_program()));
        SemanticAnalyzer analyzer(errors);
        const auto program = analyzer.analyze(*asts_.back(), imports);
        INFO((errors.diagnostics().empty() ? "" : errors.diagnostics().front().message));
        REQUIRE_FALSE(errors.has_errors());
        ModuleArtifact artifact(errors);
        REQUIRE(artifact.save(program, module, build_dir_));
        artifacts_[module] = build_dir_ / (module + ".cmod");
    }

    std::optional<DecoratedProgram> link(const std::vector<std::string>& order, ErrorReporter& errors) const {
        std::vector<fs::path> paths;
        paths.reserve(order.size());
        for (const auto& module : order) {
            paths.push_back(artifacts_.at(module));
        }
        ProgramLinker linker(errors);
        return linker.link(paths);
    }

private:
    fs::path build_dir_;
    std::vector<std::unique_ptr<ProgramNode>> asts_;
    std::map<std::string, fs::path> artifacts_;
};

fs::path reachability_build_dir(const std::string& name) {
    return fs::path(CACTUS_TEST_FIXTURES_DIR) / "reachability_test_build" / name;
}

const std::string kSpawnEnemy =
    "template Enemy:\n"
    "    Position\n"
    "    Health\n"
    "entity Spawner:\n"
    "    Stats\n"
    "rule Wave:\n"
    "    on tick:\n"
    "        spawn Enemy()\n";

}  // namespace

// ── Least fixpoint ───────────────────────────────────────────────────────────

TEST_CASE("Reachability: a template and a self add make two archetypes", "[archetype-reachability]") {
    const auto analysis = analyze(kSpawnEnemy +
                                  "rule Doom:\n"
                                  "    each:\n"
                                  "        Health\n"
                                  "    on tick:\n"
                                  "        add Dying\n");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 0);
    CHECK(analysis.sets() == std::set<TraitNames>{{"Stats"}, {"Position", "Health"}, {"Position", "Health", "Dying"}});
    CHECK(analysis.origin_sets("game.Enemy") == std::set<TraitNames>{{"Position", "Health"}, {"Position", "Health", "Dying"}});
    CHECK(analysis.origin_sets("game.Spawner") == std::set<TraitNames>{{"Stats"}});
}

TEST_CASE("Reachability: an unspawned template contributes nothing", "[archetype-reachability]") {
    const auto analysis = analyze(
        "template Enemy:\n"
        "    Health\n"
        "entity Spawner:\n"
        "    Stats\n");
    CHECK(analysis.sets() == std::set<TraitNames>{{"Stats"}});
}

TEST_CASE("Reachability: a state swap replaces the variant", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Gate:\n"
        "    Door.Closed\n"
        "rule Opens:\n"
        "    each:\n"
        "        Door.Closed\n"
        "    on tick:\n"
        "        add Door.Open\n");
    INFO(analysis.describe());
    CHECK(analysis.sets() == std::set<TraitNames>{{"Door", "Door.Closed"}, {"Door", "Door.Open"}});
}

TEST_CASE("Reachability: removing a state drops its slot and variant", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Gate:\n"
        "    Door.Closed\n"
        "    Stats\n"
        "rule Clears:\n"
        "    each:\n"
        "        Door\n"
        "    on tick:\n"
        "        remove Door\n");
    CHECK(analysis.sets() == std::set<TraitNames>{{"Door", "Door.Closed", "Stats"}, {"Stats"}});
}

TEST_CASE("Reachability: hierarchical children carry Parent", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Tank:\n"
        "    Body\n"
        "    children:\n"
        "        entity turret:\n"
        "            Crate\n");
    INFO(analysis.describe());
    CHECK(analysis.origin_sets("game.Tank") == std::set<TraitNames>{{"Body"}});
    CHECK(analysis.origin_sets("game.Tank/turret") == std::set<TraitNames>{{"Crate", "Parent"}});
}

TEST_CASE("Reachability: a spawned template brings its children", "[archetype-reachability]") {
    const auto analysis = analyze(
        "template Tank:\n"
        "    Body\n"
        "    children:\n"
        "        entity turret:\n"
        "            Crate\n"
        "rule Build:\n"
        "    on tick:\n"
        "        spawn Tank()\n");
    CHECK(analysis.sets() == std::set<TraitNames>{{"Body"}, {"Crate", "Parent"}});
}

TEST_CASE("Reachability: a projection overlays its archetype", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "rule Hit:\n"
        "    each:\n"
        "        Health\n"
        "    on tick:\n"
        "        project Flash\n");
    CHECK(analysis.sets() == std::set<TraitNames>{{"Health"}, {"Health", "Flash"}});
}

TEST_CASE("Reachability: commands apply transitively", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "rule First:\n"
        "    each:\n"
        "        Health\n"
        "    on tick:\n"
        "        add Dying\n"
        "rule Second:\n"
        "    each:\n"
        "        Dying\n"
        "    on tick:\n"
        "        add Broken\n"
        "        remove Health\n");
    CHECK(analysis.sets() == std::set<TraitNames>{{"Health"},
                                                  {"Health", "Dying"},
                                                  {"Health", "Dying", "Broken"},
                                                  {"Dying"},
                                                  {"Dying", "Broken"}});
}

TEST_CASE("Reachability: a command on a named entity and on a spawn result reaches only that entity",
          "[archetype-reachability]") {
    const auto analysis = analyze(
        "template Enemy:\n"
        "    Health\n"
        "entity Game:\n"
        "    Stats\n"
        "entity Hero:\n"
        "    Health\n"
        "    Stats\n"
        "rule Mark:\n"
        "    on tick:\n"
        "        add Dying to Game\n"
        "        let fresh = spawn Enemy()\n"
        "        add Frozen to fresh\n");
    CHECK(analysis.origin_sets("game.Game") == std::set<TraitNames>{{"Stats"}, {"Stats", "Dying"}});
    CHECK(analysis.origin_sets("game.Hero") == std::set<TraitNames>{{"Health", "Stats"}});
    CHECK(analysis.origin_sets("game.Enemy") == std::set<TraitNames>{{"Health"}, {"Health", "Frozen"}});
}

TEST_CASE("Reachability: the result is independent of declaration order", "[archetype-reachability]") {
    const std::string first =
        "rule Doom:\n"
        "    each:\n"
        "        Health\n"
        "    on tick:\n"
        "        add Dying\n";
    const std::string second =
        "rule Clean:\n"
        "    each:\n"
        "        Dying\n"
        "    on tick:\n"
        "        remove Position\n";
    const auto forward  = analyze(kSpawnEnemy + first + second);
    const auto backward = analyze(second + first + kSpawnEnemy);
    CHECK(forward.program.reachability == backward.program.reachability);
}

TEST_CASE("Reachability: the result is independent of module link order", "[archetype-reachability][linker]") {
    ModuleSet modules(reachability_build_dir("link_order"));
    modules.compile("std.core",
                    {},
                    "module std.core\n"
                    "extern event frame:\n"
                    "    dt: float\n"
                    "pub phase tick:\n"
                    "    from:\n"
                    "        frame\n"
                    "pub trait Health:\n"
                    "    var hp: int = 10\n"
                    "pub trait Dying\n");
    modules.compile("spawner",
                    {"std.core"},
                    "module spawner\n"
                    "use std.core\n"
                    "pub template Enemy:\n"
                    "    Health\n"
                    "rule Wave:\n"
                    "    on tick:\n"
                    "        spawn Enemy()\n");
    modules.compile("doom",
                    {"std.core"},
                    "module doom\n"
                    "use std.core\n"
                    "rule Doom:\n"
                    "    each:\n"
                    "        Health\n"
                    "    on tick:\n"
                    "        add Dying\n");
    ErrorReporter forward_errors;
    const auto forward = modules.link({"std.core", "spawner", "doom"}, forward_errors);
    ErrorReporter backward_errors;
    const auto backward = modules.link({"std.core", "doom", "spawner"}, backward_errors);
    REQUIRE(forward.has_value());
    REQUIRE(backward.has_value());
    CHECK(forward->reachability.trait_sets.size() == 2);
    CHECK(forward->reachability == backward->reachability);
}

TEST_CASE("Reachability: a global reduction over an empty domain still runs", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Board:\n"
        "    Stats\n"
        "rule Count:\n"
        "    each: Crate as box\n"
        "    reduce:\n"
        "        boxes = count()\n"
        "    on tick:\n"
        "        Board[Stats].n = boxes\n"
        "        emit Exploded\n"
        "rule Listen:\n"
        "    each:\n"
        "        Stats\n"
        "    on Exploded:\n"
        "        add Dying\n");
    CHECK(analysis.reachable("Count"));
    CHECK(analysis.sets().contains(TraitNames{"Stats", "Dying"}));
}

TEST_CASE("Reachability: a grouped reduction runs for groups without partners", "[archetype-reachability]") {
    const auto analysis = analyze(
        "template Box:\n"
        "    Crate\n"
        "entity Board:\n"
        "    Stats\n"
        "rule Fill:\n"
        "    pairs:\n"
        "        board: Stats as stats\n"
        "        box: Crate\n"
        "    reduce per board:\n"
        "        boxes = count()\n"
        "    on tick:\n"
        "        if boxes == 0:\n"
        "            spawn Box\n");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 0);
    CHECK(analysis.reachable("Fill"));
    CHECK(analysis.sets().contains(TraitNames{"Crate"}));
}

TEST_CASE("Reachability: a grouped reduction needs its group", "[archetype-reachability][diagnostics]") {
    const auto analysis = analyze(
        "entity Box:\n"
        "    Crate\n"
        "rule Fill:\n"
        "    pairs:\n"
        "        board: Stats as stats\n"
        "        box: Crate\n"
        "    reduce per board:\n"
        "        boxes = count()\n"
        "    on tick:\n"
        "        stats.n = boxes\n");
    INFO(analysis.describe());
    CHECK(analysis.has("rule 'game.Fill' never runs: pair binding 'board' matches no reachable archetype"));
    CHECK_FALSE(analysis.reachable("Fill"));
}

TEST_CASE("Reachability: the editor's spawn_template can spawn every pub template", "[archetype-reachability]") {
    const auto analysis = analyze(
        "pub extern func spawn_template(template_name: string, position_2d: vec2, position_3d: vec3) entity_id\n"
        "pub template Robot:\n"
        "    Health\n"
        "template Hidden:\n"
        "    Crate\n"
        "entity Board:\n"
        "    Stats\n"
        "rule Palette:\n"
        "    on tick:\n"
        "        let id = spawn_template(\"Robot\", vec2(0.0, 0.0), vec3(0.0, 0.0, 0.0))\n",
        "std.editor");
    INFO(analysis.describe());
    const auto& handlers = analysis.program.execution_graph.handlers;
    REQUIRE(handlers.size() == 1);
    CHECK(handlers[0].contract.native_spawns ==
          std::vector{make_symbol_id(SymbolKind::Func, "std.editor", "spawn_template")});
    CHECK(analysis.sets() == std::set<TraitNames>{{"Stats"}, {"Health"}});
}

TEST_CASE("Reachability: native creations name stdlib functions", "[archetype-reachability]") {
    CHECK(native_creation("std.editor.spawn_template")->pub_templates);
    CHECK(native_creation("game.spawn_template") == nullptr);
}

// ── Unknown targets ──────────────────────────────────────────────────────────

TEST_CASE("Reachability: an add to an unknown entity makes the trait free", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "entity Chain:\n"
        "    Link\n"
        "rule Freeze:\n"
        "    each:\n"
        "        Link\n"
        "    on tick:\n"
        "        add Frozen to target\n");
    CHECK(analysis.free_traits() == TraitNames{"Frozen"});
    CHECK(analysis.sets() == std::set<TraitNames>{{"Health"}, {"Link"}});
}

TEST_CASE("Reachability: a free trait matches as present and as absent", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "entity Chain:\n"
        "    Link\n"
        "rule Freeze:\n"
        "    each:\n"
        "        Link\n"
        "    on tick:\n"
        "        add Frozen to target\n"
        "rule Thaw:\n"
        "    each:\n"
        "        Health\n"
        "        Frozen\n"
        "    on tick:\n"
        "        add Broken\n"
        "rule Warm:\n"
        "    each:\n"
        "        Health\n"
        "    without:\n"
        "        Frozen\n"
        "    on tick:\n"
        "        add Dying\n");
    CHECK(analysis.reachable("Thaw"));
    CHECK(analysis.reachable("Warm"));
    CHECK(analysis.sets().contains(TraitNames{"Health", "Broken"}));
    CHECK(analysis.sets().contains(TraitNames{"Health", "Dying"}));
}

TEST_CASE("Reachability: an add to a pair binding stays in that binding's domain", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Ball:\n"
        "    Body\n"
        "entity Box:\n"
        "    Crate\n"
        "rule Smash:\n"
        "    pairs:\n"
        "        body:\n"
        "            Body\n"
        "        box:\n"
        "            Crate\n"
        "    on tick:\n"
        "        add Broken to box\n");
    CHECK(analysis.free_traits().empty());
    CHECK(analysis.sets() == std::set<TraitNames>{{"Body"}, {"Crate"}, {"Crate", "Broken"}});
}

TEST_CASE("Reachability: extern rule commands are approximated", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "extern rule HostSelect:\n"
        "    on tick:\n"
        "        commands:\n"
        "            add Selected\n");
    CHECK(analysis.free_traits() == TraitNames{"Selected"});
}

TEST_CASE("Reachability: an unknown-target state add maps each archetype without doubling", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "entity Chain:\n"
        "    Link\n"
        "rule Shut:\n"
        "    each:\n"
        "        Link\n"
        "    on tick:\n"
        "        add Door.Closed to target\n"
        "        remove Door from target\n");
    CHECK(analysis.free_traits().empty());
    CHECK(analysis.sets() == std::set<TraitNames>{{"Health"},
                                                  {"Health", "Door", "Door.Closed"},
                                                  {"Link"},
                                                  {"Link", "Door", "Door.Closed"}});
}

// ── Widening ─────────────────────────────────────────────────────────────────

TEST_CASE("Reachability: past the bound the most splitting trait becomes free, deterministically",
          "[archetype-reachability]") {
    const std::string source =
        "entity Hero:\n"
        "    Health\n"
        "rule A:\n"
        "    each:\n"
        "        Health\n"
        "    on tick:\n"
        "        add Dying\n"
        "rule B:\n"
        "    each:\n"
        "        Health\n"
        "    on tick:\n"
        "        add Broken\n"
        "rule C:\n"
        "    each:\n"
        "        Health\n"
        "    on tick:\n"
        "        add Frozen\n";
    const auto unbounded = analyze(source);
    CHECK(unbounded.sets().size() == 8);
    CHECK(unbounded.program.reachability.widened_traits.empty());

    const auto widened = analyze(source, "game", ReachabilityOptions{.widening_bound = 4});
    REQUIRE_FALSE(widened.program.reachability.widened_traits.empty());
    CHECK(widened.program.reachability.trait_sets.size() <= 4);
    for (const auto& trait : widened.program.reachability.widened_traits) {
        CHECK(std::ranges::contains(widened.program.reachability.free_traits, trait.trait));
    }
    const auto again = analyze(source, "game", ReachabilityOptions{.widening_bound = 4});
    CHECK(widened.program.reachability == again.program.reachability);
}

// Rules that each add one trait to every `Health` entity, so `Hero`'s origin reaches 2^n trait sets.
std::string independent_adds(const std::vector<std::string>& traits) {
    std::string rules;
    for (const auto& trait : traits) {
        rules.append("rule Add").append(trait).append(":\n    each:\n        Health\n    on tick:\n        add ").append(trait).append("\n");
    }
    return rules;
}

const std::string kHeroAndBox =
    "entity Hero:\n"
    "    Health\n"
    "entity Box:\n"
    "    Crate\n";

TEST_CASE("Reachability: widening frees a trait only in the origin that passes the bound",
          "[archetype-reachability][widening]") {
    const auto analysis =
        analyze(kHeroAndBox + independent_adds({"Dying", "Broken", "Frozen"}), "game", ReachabilityOptions{.widening_bound = 2});
    INFO(analysis.describe());
    REQUIRE_FALSE(analysis.program.reachability.widened_traits.empty());
    CHECK(analysis.widened_origins() == analysis.origins_with("Health"));
    CHECK(analysis.free_where("Crate") == std::set<TraitNames>{{}});
    CHECK(analysis.free_where("Health") == std::set<TraitNames>{{"Broken", "Dying", "Frozen"}});
    CHECK(analysis.sets() == std::set<TraitNames>{{"Health"}, {"Crate"}});
}

TEST_CASE("Reachability: a trait widened in one origin does not match another origin's domain",
          "[archetype-reachability][widening]") {
    const auto analysis = analyze(kHeroAndBox + independent_adds({"Dying", "Broken", "Frozen"}) +
                                      "rule Crush:\n"
                                      "    each:\n"
                                      "        Crate\n"
                                      "        Dying\n"
                                      "    on tick:\n"
                                      "        add Flash\n",
                                  "game",
                                  ReachabilityOptions{.widening_bound = 2});
    CHECK(analysis.has("no reachable archetype carries"));
    CHECK_FALSE(analysis.reachable("Crush"));
}

TEST_CASE("Reachability: a trait added to an unknown target stays free in every origin",
          "[archetype-reachability][widening]") {
    const auto analysis = analyze(kHeroAndBox +
                                  "entity Pointer:\n"
                                  "    Link\n"
                                  "rule Freeze:\n"
                                  "    each:\n"
                                  "        Link as l\n"
                                  "    on tick:\n"
                                  "        add Frozen to l.target\n");
    CHECK(analysis.free_where("Health") == std::set<TraitNames>{{"Frozen"}});
    CHECK(analysis.free_where("Crate") == std::set<TraitNames>{{"Frozen"}});
    CHECK(analysis.free_where("Link") == std::set<TraitNames>{{"Frozen"}});
}

TEST_CASE("Reachability: widening during the fixpoint gives a fresh run's result",
          "[archetype-reachability][widening]") {
    const auto source  = kHeroAndBox + independent_adds({"Dying", "Broken", "Frozen", "Flash"});
    const auto widened = analyze(source, "game", ReachabilityOptions{.widening_bound = 4});
    REQUIRE_FALSE(widened.program.reachability.widened_traits.empty());
    const auto fresh = analyze(source,
                               "game",
                               ReachabilityOptions{.widening_bound  = 1U << 20U,
                                                   .initially_free = widened.program.reachability.widened_traits});
    CHECK(fresh.program.reachability.widened_traits.empty());
    CHECK(fresh.program.reachability.trait_sets == widened.program.reachability.trait_sets);
    CHECK(fresh.program.reachability.origins == widened.program.reachability.origins);
    CHECK(fresh.program.reachability.free_traits == widened.program.reachability.free_traits);
    CHECK(fresh.program.reachability.unreachable_handlers == widened.program.reachability.unreachable_handlers);
}

TEST_CASE("Reachability: the bound is checked after each handler", "[archetype-reachability][widening]") {
    const auto source = kHeroAndBox + independent_adds({"Dying", "Broken", "Frozen", "Flash", "Selected", "Body"});
    const auto unbounded = analyze(source);
    CHECK(unbounded.program.reachability.peak_entities == 65);
    const auto bounded = analyze(source, "game", ReachabilityOptions{.widening_bound = 8});
    CHECK(bounded.program.reachability.peak_entities <= 16);
}

TEST_CASE("Reachability: widening is the same for any declaration order", "[archetype-reachability][widening]") {
    const auto adds     = independent_adds({"Dying", "Broken", "Frozen", "Flash"});
    const auto forward  = analyze(kHeroAndBox + adds, "game", ReachabilityOptions{.widening_bound = 4});
    const auto backward = analyze(adds + kHeroAndBox, "game", ReachabilityOptions{.widening_bound = 4});
    CHECK(forward.program.reachability == backward.program.reachability);
}

TEST_CASE("Reachability: widening is the same for any module link order",
          "[archetype-reachability][widening][linker]") {
    ModuleSet modules(reachability_build_dir("widening_link_order"));
    std::string core =
        "module std.core\n"
        "extern event frame:\n"
        "    dt: float\n"
        "pub phase tick:\n"
        "    from:\n"
        "        frame\n"
        "pub trait Health:\n"
        "    var hp: int = 10\n"
        "pub trait Crate\n";
    std::vector<std::string> names;
    for (int index = 0; index < 13; ++index) {
        names.push_back("T" + std::to_string(index));
        core += "pub trait " + names.back() + "\n";
    }
    modules.compile("std.core", {}, core);
    modules.compile("cells", {"std.core"}, "module cells\nuse std.core\nentity Hero:\n    Health\n" + independent_adds(names));
    modules.compile("boxes", {"std.core"}, "module boxes\nuse std.core\nentity Box:\n    Crate\n");
    ErrorReporter forward_errors;
    const auto forward = modules.link({"std.core", "cells", "boxes"}, forward_errors);
    ErrorReporter backward_errors;
    const auto backward = modules.link({"std.core", "boxes", "cells"}, backward_errors);
    REQUIRE(forward.has_value());
    REQUIRE(backward.has_value());
    REQUIRE_FALSE(forward->reachability.widened_traits.empty());
    CHECK(forward->reachability == backward->reachability);
}

// ── Trigger producers ────────────────────────────────────────────────────────

TEST_CASE("Reachability: phase, extern and load triggers always have a producer", "[archetype-reachability]") {
    const auto analysis = analyze(
        "event load\n"
        "entity Hero:\n"
        "    Health\n"
        "rule OnTick:\n"
        "    each:\n"
        "        Health\n"
        "    on tick:\n"
        "        add Dying\n"
        "rule OnFrame:\n"
        "    each:\n"
        "        Health\n"
        "    on frame:\n"
        "        add Broken\n");
    CHECK(analysis.reachable("OnTick"));
    CHECK(analysis.reachable("OnFrame"));
    CHECK(analysis.sets().contains(TraitNames{"Health", "Dying", "Broken"}));
}

TEST_CASE("Reachability: an event has a producer only when a reachable handler emits it", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "rule Emitter:\n"
        "    each:\n"
        "        Health\n"
        "    on tick:\n"
        "        emit Exploded\n"
        "rule Listener:\n"
        "    each:\n"
        "        Health\n"
        "    on Exploded:\n"
        "        add Dying\n"
        "rule DeadEmitter:\n"
        "    each:\n"
        "        Crate\n"
        "    on tick:\n"
        "        emit Exploded\n");
    CHECK(analysis.reachable("Listener"));
    CHECK_FALSE(analysis.reachable("DeadEmitter"));
    CHECK(analysis.sets().contains(TraitNames{"Health", "Dying"}));
}

TEST_CASE("Reachability: an event emitted only by an unreachable handler has no producer", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "rule DeadEmitter:\n"
        "    each:\n"
        "        Crate\n"
        "    on tick:\n"
        "        emit Exploded\n"
        "rule Listener:\n"
        "    each:\n"
        "        Health\n"
        "    on Exploded:\n"
        "        add Dying\n");
    CHECK_FALSE(analysis.reachable("Listener"));
    CHECK(analysis.sets() == std::set<TraitNames>{{"Health"}});
}

TEST_CASE("Reachability: on added has a producer from a seed or a gaining transition", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "rule Doom:\n"
        "    each:\n"
        "        Health\n"
        "    on tick:\n"
        "        add Dying\n"
        "rule Seeded:\n"
        "    each:\n"
        "        Health\n"
        "    on added Health:\n"
        "        add Stats\n"
        "rule Gained:\n"
        "    each:\n"
        "        Dying\n"
        "    on added Dying:\n"
        "        add Broken\n"
        "rule Never:\n"
        "    each:\n"
        "        Frozen\n"
        "    on added Frozen:\n"
        "        add Broken\n");
    CHECK(analysis.reachable("Seeded"));
    CHECK(analysis.reachable("Gained"));
    CHECK_FALSE(analysis.reachable("Never"));
}

TEST_CASE("Reachability: on removed has a producer from a remove", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "    Dying\n"
        "rule Heal:\n"
        "    each:\n"
        "        Dying\n"
        "    on tick:\n"
        "        remove Dying\n"
        "rule Healed:\n"
        "    each:\n"
        "        Health\n"
        "    on removed Dying:\n"
        "        add Stats\n"
        "rule NeverRemoved:\n"
        "    each:\n"
        "        Dying\n"
        "    on removed Health:\n"
        "        add Broken\n");
    CHECK(analysis.reachable("Healed"));
    CHECK_FALSE(analysis.reachable("NeverRemoved"));
}

TEST_CASE("Reachability: destroying an entity produces no on removed", "[archetype-reachability]") {
    const auto analysis = analyze(
        "entity Box:\n"
        "    Crate\n"
        "    Body\n"
        "rule Smash:\n"
        "    each:\n"
        "        Crate\n"
        "    on tick:\n"
        "        destroy\n"
        "rule Smashed:\n"
        "    each:\n"
        "        Body\n"
        "    on removed Crate:\n"
        "        add Broken\n");
    CHECK_FALSE(analysis.reachable("Smashed"));
}
// ── Self-contradictory domains ───────────────────────────────────────────────

TEST_CASE("Reachability: a domain requiring two variants of one state is an error in any module",
          "[archetype-reachability][diagnostics]") {
    const std::string rule =
        "entity Gate:\n"
        "    Door.Closed\n"
        "rule Both:\n"
        "    each:\n"
        "        Door.Open\n"
        "        Door.Closed\n"
        "    on tick:\n"
        "        add Broken\n";
    for (const std::string module : {"game", "std.gates"}) {
        const auto analysis = analyze(rule, module);
        INFO(analysis.describe());
        CHECK(analysis.error_count() == 1);
        CHECK(analysis.has("rule '" + module + ".Both' can never match"));
        CHECK(analysis.has("two variants of state '" + module + ".Door'"));
    }
}

TEST_CASE("Reachability: on removed of a trait the domain requires is self-contradictory",
          "[archetype-reachability][diagnostics]") {
    const auto analysis = analyze(
        "entity Box:\n"
        "    Crate\n"
        "rule Gone:\n"
        "    each:\n"
        "        Crate\n"
        "    on removed Crate:\n"
        "        add Broken\n",
        "std.boxes");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 1);
    CHECK(analysis.has("rule 'std.boxes.Gone' can never match: it requires and excludes 'std.boxes.Crate'"));
}

// ── Dead domains and filters ─────────────────────────────────────────────────

TEST_CASE("Reachability: a user rule whose traits never meet is an error", "[archetype-reachability][diagnostics]") {
    const auto analysis = analyze(
        "entity Ball:\n"
        "    Body\n"
        "entity Box:\n"
        "    Crate\n"
        "rule Both:\n"
        "    each:\n"
        "        Body\n"
        "        Crate\n"
        "    on tick:\n"
        "        add Broken\n");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 1);
    CHECK(analysis.has("rule 'game.Both' never runs: no reachable archetype carries game.Body and game.Crate together"));
}

TEST_CASE("Reachability: a reached domain compiles", "[archetype-reachability][diagnostics]") {
    const auto analysis = analyze(kSpawnEnemy +
                                  "rule Doom:\n"
                                  "    each:\n"
                                  "        Health\n"
                                  "    on tick:\n"
                                  "        add Dying\n");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 0);
}

TEST_CASE("Reachability: an unreached pair binding is an error", "[archetype-reachability][diagnostics]") {
    const auto analysis = analyze(
        "entity Ball:\n"
        "    Body\n"
        "rule Smash:\n"
        "    pairs:\n"
        "        body:\n"
        "            Body\n"
        "        box:\n"
        "            Crate\n"
        "    on tick:\n"
        "        add Broken to box\n");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 1);
    CHECK(analysis.has("rule 'game.Smash' never runs: pair binding 'box' matches no reachable archetype"));
}

TEST_CASE("Reachability: a without: trait no matching archetype carries is an error",
          "[archetype-reachability][diagnostics]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "entity Ice:\n"
        "    Frozen\n"
        "rule Warm:\n"
        "    each:\n"
        "        Health\n"
        "    without:\n"
        "        Frozen\n"
        "    on tick:\n"
        "        add Dying\n");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 1);
    CHECK(analysis.has("rule 'game.Warm': `without: game.Frozen` excludes nothing"));
}

TEST_CASE("Reachability: a live without: compiles", "[archetype-reachability][diagnostics]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "    Frozen\n"
        "entity Other:\n"
        "    Health\n"
        "rule Warm:\n"
        "    each:\n"
        "        Health\n"
        "    without:\n"
        "        Frozen\n"
        "    on tick:\n"
        "        add Dying\n");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 0);
}

// ── Missing producers ────────────────────────────────────────────────────────

TEST_CASE("Reachability: an event nobody emits is an error", "[archetype-reachability][diagnostics]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "rule Boom:\n"
        "    each:\n"
        "        Health\n"
        "    on Exploded:\n"
        "        add Dying\n");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 1);
    CHECK(analysis.has("handler 'game.Boom/on game.Exploded' never runs: nothing produces 'game.Exploded'"));
}

TEST_CASE("Reachability: on added of a trait nothing gains is an error", "[archetype-reachability][diagnostics]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "rule Doomed:\n"
        "    each:\n"
        "        Health\n"
        "    on added Dying:\n"
        "        add Broken\n");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 1);
    CHECK(analysis.has("nothing produces 'added game.Dying'"));
}

TEST_CASE("Reachability: an extern event always has a producer", "[archetype-reachability][diagnostics]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "rule OnFrame:\n"
        "    each:\n"
        "        Health\n"
        "    on frame:\n"
        "        add Dying\n");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 0);
}

TEST_CASE("Reachability: a dead domain and a missing producer on one handler give one error",
          "[archetype-reachability][diagnostics]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "rule Boom:\n"
        "    each:\n"
        "        Crate\n"
        "    on Exploded:\n"
        "        add Dying\n");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 1);
    CHECK(analysis.has("rule 'game.Boom' never runs"));
}

TEST_CASE("Reachability: an emitter in an unreachable stdlib handler does not count",
          "[archetype-reachability][diagnostics][linker]") {
    ModuleSet modules(reachability_build_dir("dead_stdlib_emitter"));
    modules.compile("std.core",
                    {},
                    "module std.core\n"
                    "extern event frame:\n"
                    "    dt: float\n"
                    "pub phase tick:\n"
                    "    from:\n"
                    "        frame\n"
                    "pub trait Health:\n"
                    "    var hp: int = 10\n"
                    "pub trait Shield\n"
                    "pub trait Dying\n"
                    "pub event Hit\n"
                    "rule Deflect:\n"
                    "    each:\n"
                    "        Shield\n"
                    "    on tick:\n"
                    "        emit Hit\n");
    modules.compile("game",
                    {"std.core"},
                    "module game\n"
                    "use std.core\n"
                    "entity Hero:\n"
                    "    Health\n"
                    "rule Struck:\n"
                    "    each:\n"
                    "        Health\n"
                    "    on Hit:\n"
                    "        add Dying\n");
    ErrorReporter errors;
    const auto linked = modules.link({"std.core", "game"}, errors);
    CHECK_FALSE(linked.has_value());
    const auto& diagnostics = errors.diagnostics();
    REQUIRE(diagnostics.size() == 1);
    CHECK(diagnostics.front().message.contains("handler 'game.Struck/on std.core.Hit' never runs"));
}

// ── Stdlib pruning ───────────────────────────────────────────────────────────

TEST_CASE("Reachability: unreached stdlib rules and unproduced stdlib triggers compile and are recorded",
          "[archetype-reachability][diagnostics]") {
    const auto analysis = analyze(
        "entity Hero:\n"
        "    Health\n"
        "rule Physics:\n"
        "    each:\n"
        "        Body\n"
        "    on tick:\n"
        "        add Dying\n"
        "rule Save:\n"
        "    each:\n"
        "        Health\n"
        "    on Exploded:\n"
        "        add Dying\n"
        "rule Cold:\n"
        "    each:\n"
        "        Health\n"
        "    without:\n"
        "        Frozen\n"
        "    on tick:\n"
        "        add Broken\n",
        "std.physics");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 0);
    CHECK_FALSE(analysis.reachable("Physics"));
    CHECK_FALSE(analysis.reachable("Save"));
    CHECK(analysis.reachable("Cold"));
}

// ── Observable spawn order ───────────────────────────────────────────────────

namespace {

const std::string kPickups =
    "trait Pickup:\n"
    "    var value: int = 0\n"
    "template Coin:\n"
    "    Pickup\n"
    "template Gem:\n"
    "    Pickup\n"
    "    Crate\n";

std::string spawners(const std::string& gem_extra = "") {
    return "rule SpawnCoins:\n"
           "    on tick:\n"
           "        spawn Coin()\n"
           "rule SpawnGems:\n" +
           gem_extra +
           "    on tick:\n"
           "        spawn Gem()\n";
}

const std::string kLimitReader =
    "rule Take:\n"
    "    each:\n"
    "        Pickup as p\n"
    "    limit: 1\n"
    "    on tick:\n"
    "        p.value = 1\n";

}  // namespace

TEST_CASE("Reachability: two unordered spawners feeding a limit: rule are an error",
          "[archetype-reachability][spawn-order]") {
    const auto analysis = analyze(kPickups + spawners() + kLimitReader);
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 1);
    CHECK(analysis.has("the order of spawns by 'game.SpawnCoins/on game.tick' and 'game.SpawnGems/on game.tick' is "
                       "observable by 'game.Take/on game.tick'"));
    CHECK(analysis.has("after: game.SpawnCoins"));
    CHECK(analysis.has("after: game.SpawnGems"));
}

TEST_CASE("Reachability: ordering the spawners either way compiles", "[archetype-reachability][spawn-order]") {
    const auto gems_after = analyze(kPickups + spawners("    after:\n        SpawnCoins\n") + kLimitReader);
    INFO(gems_after.describe());
    CHECK(gems_after.error_count() == 0);
    const auto coins_after = analyze(kPickups +
                                     "rule SpawnGems:\n"
                                     "    on tick:\n"
                                     "        spawn Gem()\n"
                                     "rule SpawnCoins:\n"
                                     "    after:\n"
                                     "        SpawnGems\n"
                                     "    on tick:\n"
                                     "        spawn Coin()\n" +
                                     kLimitReader);
    INFO(coins_after.describe());
    CHECK(coins_after.error_count() == 0);
}

TEST_CASE("Reachability: spawners whose shared readers only commute compile", "[archetype-reachability][spawn-order]") {
    const auto analysis = analyze(kPickups + spawners() +
                                  "rule Grow:\n"
                                  "    each:\n"
                                  "        Pickup as p\n"
                                  "    on tick:\n"
                                  "        p.value += 1\n");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 0);
}

TEST_CASE("Reachability: a reader that sees only one spawner's entities compiles",
          "[archetype-reachability][spawn-order]") {
    const auto analysis = analyze(kPickups + spawners() +
                                  "rule Take:\n"
                                  "    each:\n"
                                  "        Pickup as p\n"
                                  "        Crate\n"
                                  "    limit: 1\n"
                                  "    on tick:\n"
                                  "        p.value = 1\n");
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 0);
}

TEST_CASE("Reachability: a lifecycle spawner runs after the phase spawner that feeds it",
          "[archetype-reachability][spawn-order]") {
    const auto analysis = analyze(kPickups +
                                  "rule SpawnCoins:\n"
                                  "    on tick:\n"
                                  "        spawn Coin()\n"
                                  "rule SpawnGems:\n"
                                  "    each:\n"
                                  "        Pickup\n"
                                  "    on added Pickup:\n"
                                  "        spawn Gem()\n" +
                                  kLimitReader);
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 0);
}

TEST_CASE("Reachability: spawners in different phases compile", "[archetype-reachability][spawn-order]") {
    const auto analysis = analyze(kPickups +
                                  "phase late:\n"
                                  "    after:\n"
                                  "        tick\n"
                                  "rule SpawnCoins:\n"
                                  "    on tick:\n"
                                  "        spawn Coin()\n"
                                  "rule SpawnGems:\n"
                                  "    on late:\n"
                                  "        spawn Gem()\n" +
                                  kLimitReader);
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 0);
}

namespace {

// Readers of `Pickup` that also need a log, a bar or a kept relation.
const std::string kPairWorld =
    "trait Log:\n"
    "    var n: int = 0\n"
    "trait Bar:\n"
    "    let owner: entity_id\n"
    "trait Mark\n"
    "event Seen\n"
    "entity Book:\n"
    "    Log\n"
    "    Bar:\n"
    "        owner = Book\n"
    "relation Near:\n"
    "    from: Pickup\n"
    "    to: Log\n"
    "relation Close:\n"
    "    from: Pickup\n"
    "    to: Log\n";

Analysis read_pickups(const std::string& reader, const std::string& gem_extra = "") {
    return analyze(kPickups + kPairWorld + spawners(gem_extra) + reader);
}

std::string pair_rule(const std::string& left, const std::string& right, const std::string& rest) {
    return "rule Read:\n    pairs:\n        " + left + "\n        " + right + "\n" + rest;
}

const std::string kLog  = "log: Log";
const std::string kItem = "item: Pickup";
const std::string kBar  = "bar: Bar";

void check_observed(const std::string& reader) {
    const auto analysis = read_pickups(reader);
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 1);
    CHECK(analysis.has("is observable by 'game.Read/on game.tick'"));
    const auto ordered = read_pickups(reader, "    after:\n        SpawnCoins\n");
    INFO(ordered.describe());
    CHECK(ordered.error_count() == 0);
}

void check_hidden(const std::string& reader) {
    const auto analysis = read_pickups(reader);
    INFO(analysis.describe());
    CHECK(analysis.error_count() == 0);
}

const std::string kKeepNear =
    "group links:\n"
    "    phase: tick\n"
    "rule KeepNear:\n"
    "    pairs:\n"
    "        item: Pickup\n"
    "        log: Log\n"
    "    group: links\n"
    "    keep Near(item, log)\n";

}  // namespace

TEST_CASE("Reachability: a pair limit observes the order of the other binding",
          "[archetype-reachability][spawn-order]") {
    check_observed(
        pair_rule(kLog, kItem, "    limit: 1 per log\n    on tick:\n        log[Log].n = item[Pickup].value\n"));
    check_observed(
        pair_rule(kItem, kLog, "    limit: 1 per log\n    on tick:\n        log[Log].n = item[Pickup].value\n"));
    check_observed(pair_rule(kLog, kItem, "    limit: 1\n    on tick:\n        emit Seen\n"));
    check_hidden(pair_rule(kItem, kLog, "    limit: 1 per item\n    on tick:\n        item[Pickup].value = 1\n"));
}

TEST_CASE("Reachability: a pair pass that acts for each row observes both bindings",
          "[archetype-reachability][spawn-order]") {
    check_observed(pair_rule(kLog, kItem, "    on tick:\n        emit Seen to log\n"));
    check_observed(pair_rule(kItem, kLog, "    on tick:\n        emit Seen to log\n"));
    check_observed(pair_rule(kLog, kItem, "    on tick:\n        Book[Log].n = item[Pickup].value\n"));
}

TEST_CASE("Reachability: reductions hide the order of the rows they fold", "[archetype-reachability][spawn-order]") {
    const std::string count = "        n = count()\n    on tick:\n";
    check_hidden(
        pair_rule(kLog, kItem, "    reduce per log:\n" + count + "        if n > 0:\n            emit Seen to log\n"));
    check_hidden(pair_rule(kLog, kItem, "    reduce:\n" + count + "        Book[Log].n = n\n"));
    check_observed(pair_rule(
        kLog, kItem, "    reduce per item:\n" + count + "        if n > 0:\n            emit Seen to item\n"));
    check_hidden("rule Read:\n    each: Pickup\n    reduce:\n" + count + "        Book[Log].n = n\n");
}

TEST_CASE("Reachability: a rounding product observes the order of its rows", "[archetype-reachability][spawn-order]") {
    const auto product = [](const std::string& factor) {
        return "        p = product(" + factor + ")\n    on tick:\n        if p > " +
               (factor.contains("1.") ? "0.0" : "0") + ":\n            Book[Log].n = 1\n";
    };
    check_observed(pair_rule(kLog, "item: Pickup as p", "    reduce per log:\n" + product("p.value * 1.5")));
    check_hidden(pair_rule(kLog, "item: Pickup as p", "    reduce per log:\n" + product("p.value")));
    check_observed("rule Read:\n    each: Pickup as p\n    reduce:\n" + product("p.value * 1.5"));
    check_hidden("rule Read:\n    each: Pickup as p\n    reduce:\n" + product("p.value"));
}

TEST_CASE("Reachability: a partner fixed by the other binding hides its order",
          "[archetype-reachability][spawn-order]") {
    const std::string joined = "    where: bar[Bar].owner == item\n";
    const std::string first =
        joined + "    limit: 1 per bar\n    on tick:\n        bar[Mark2].n = item[Pickup].value\n";
    const std::string bar = "bar:\n            Bar\n            Mark2";
    const std::string world =
        "trait Mark2:\n    var n: int = 0\nentity Tab:\n    Mark2\n    Bar:\n        owner = Book\n";
    check_hidden(world + pair_rule(bar, kItem, first));
    check_hidden(world + pair_rule(kItem, bar, first));
    check_hidden(pair_rule(kBar, kItem, joined + "    on tick:\n        emit Seen to bar\n"));
    check_observed(pair_rule(kItem, kBar, joined + "    on tick:\n        emit Seen to bar\n"));
}

TEST_CASE("Reachability: adding a trait to a binding counts only when its order can be seen",
          "[archetype-reachability][spawn-order]") {
    const auto resolved = [](const std::string& extra) {
        auto analysis = read_pickups(
            "rule Read:\n    pairs:\n        log: Log\n        item: Pickup\n"
            "    limit: 1 per item\n    on tick:\n        add Mark to item\n" +
            extra);
        return analysis.error_count();
    };
    CHECK(resolved("rule Use:\n    each: Mark\n    after: Read\n    on tick:\n        remove Mark\n") == 0);
    CHECK(resolved("rule Use:\n    each: Pickup as p\n    on added Mark:\n        p.value += 1\n") == 1);
}

TEST_CASE("Reachability: kept relation rows carry spawn order", "[archetype-reachability][spawn-order]") {
    const std::string limited =
        "    after: links\n    limit: 1\n    on tick:\n        Book[Log].n = r.from[Pickup].value\n";
    check_observed(kKeepNear + "rule Read:\n    each: Near as r\n" + limited);
    check_observed(kKeepNear + pair_rule(kLog,
                                         "r: Near",
                                         "    after: links\n    where: r.to == log\n    limit: 1 per log\n"
                                         "    on tick:\n        log[Log].n = r.from[Pickup].value\n"));
    check_observed(kKeepNear +
                   "rule KeepClose:\n    each: Near as r\n    group: links\n    keep Close(r.from, r.to)\n"
                   "rule Read:\n    each: Close as r\n" +
                   limited);
    check_hidden(kKeepNear + pair_rule(kItem,
                                       kLog,
                                       "    after: links\n    where: Near(item, log)\n    limit: 1 per item\n"
                                       "    on tick:\n        item[Pickup].value = 1\n"));
}

TEST_CASE("Delayed cycle report: link order does not change the report", "[archetype-reachability][delivery-cycles]") {
    ModuleSet modules(reachability_build_dir("delayed_cycle_link_order"));
    modules.compile("signals",
                    {},
                    "module signals\n"
                    "pub extern event frame:\n"
                    "    dt: float\n"
                    "pub event Ping\n"
                    "pub event Pong\n"
                    "rule Serve:\n"
                    "    on frame:\n"
                    "        emit Ping\n");
    modules.compile("left",
                    {"signals"},
                    "module left\n"
                    "use signals\n"
                    "rule PingSide:\n"
                    "    on signals.Ping:\n"
                    "        emit signals.Pong\n");
    modules.compile("right",
                    {"signals"},
                    "module right\n"
                    "use signals\n"
                    "rule PongSide:\n"
                    "    on signals.Pong:\n"
                    "        emit signals.Ping\n");
    const auto infos = [&](const std::vector<std::string>& order) {
        ErrorReporter errors;
        REQUIRE(modules.link(order, errors).has_value());
        std::vector<Diagnostic> found;
        std::ranges::copy_if(errors.diagnostics(), std::back_inserter(found), [](const Diagnostic& d) {
            return d.level == DiagnosticLevel::Info;
        });
        return found;
    };
    const auto forward = infos({"signals", "left", "right"});
    REQUIRE(forward.size() == 1);
    CHECK(forward[0].message.ends_with(": left.PingSide/on signals.Ping, right.PongSide/on signals.Pong"));
    CHECK(forward[0].location.filename == "left.cactus");
    CHECK(forward == infos({"signals", "right", "left"}));
}

// ── Never-destroyed spawns ───────────────────────────────────────────────────

TEST_CASE("Never destroyed: a spawn every tick with no destroyer is warned at the spawn",
          "[archetype-reachability][never-destroyed]") {
    const auto analysis = analyze(
        "template Spark:\n"
        "    Position\n"
        "rule Emit:\n"
        "    on tick:\n"
        "        spawn Spark()\n");
    INFO(analysis.describe());
    REQUIRE(analysis.never_destroyed("Spark") == 1);
    const auto warning = std::ranges::find_if(analysis.diagnostics, [](const Diagnostic& d) {
        return d.message.contains("never destroyed");
    });
    CHECK(warning->location.line == 32);
    CHECK(warning->message.contains("std.time.Span with std.time.Ending.Expires"));
    CHECK_FALSE(warning->message.contains("Lifetime"));
    CHECK(warning->message.contains("single"));
    CHECK(analysis.error_count() == 0);
}

TEST_CASE("Never destroyed: a guarded spawn gets the same message", "[archetype-reachability][never-destroyed]") {
    const auto analysis = analyze(
        "trait Arena:\n"
        "    var boss_spawned: bool = false\n"
        "entity Ring:\n"
        "    Arena\n"
        "template Boss:\n"
        "    Health\n"
        "rule SpawnBoss:\n"
        "    each:\n"
        "        Arena as arena\n"
        "    on tick:\n"
        "        if not arena.boss_spawned:\n"
        "            arena.boss_spawned = true\n"
        "            spawn Boss()\n");
    INFO(analysis.describe());
    REQUIRE(analysis.never_destroyed("Boss") == 1);
    for (const auto& diagnostic : analysis.diagnostics) {
        CHECK_FALSE(diagnostic.message.contains("unbounded"));
        CHECK_FALSE(diagnostic.message.contains("grow"));
    }
}

TEST_CASE("Never destroyed: an expiring span that destroys its entity silences it",
          "[archetype-reachability][never-destroyed]") {
    const auto analysis = analyze(
        "trait Span:\n"
        "    var elapsed: float = 0.0\n"
        "state Ending:\n"
        "    Expires\n"
        "template Spark:\n"
        "    Position\n"
        "    Span\n"
        "    Ending.Expires\n"
        "rule Emit:\n"
        "    on tick:\n"
        "        spawn Spark()\n"
        "rule Expire:\n"
        "    each:\n"
        "        Span\n"
        "        Ending.Expires\n"
        "    on tick:\n"
        "        destroy\n");
    INFO(analysis.describe());
    CHECK(analysis.never_destroyed("Spark") == 0);
}

TEST_CASE("Never destroyed: a load-time spawn is not warned", "[archetype-reachability][never-destroyed]") {
    const auto analysis = analyze(
        "event load\n"
        "template Tree:\n"
        "    Position\n"
        "rule Plant:\n"
        "    on load:\n"
        "        for i in range(0, 10):\n"
        "            spawn Tree()\n");
    INFO(analysis.describe());
    CHECK(analysis.never_destroyed("Tree") == 0);
}

TEST_CASE("Never destroyed: a startup arrival handler runs once", "[archetype-reachability][never-destroyed]") {
    const auto analysis = analyze(
        "template Tree:\n"
        "    Position\n"
        "entity Seed:\n"
        "    Crate\n"
        "rule Plant:\n"
        "    each:\n"
        "        Crate\n"
        "    on added Crate:\n"
        "        spawn Tree()\n"
        "rule Mark:\n"
        "    each:\n"
        "        Health\n"
        "    on tick:\n"
        "        add Dying\n");
    INFO(analysis.describe());
    CHECK(analysis.never_destroyed("Tree") == 0);
}

TEST_CASE("Never destroyed: a lifecycle handler a phase feeds recurs", "[archetype-reachability][never-destroyed]") {
    const auto analysis = analyze(
        "template Tree:\n"
        "    Position\n"
        "entity Seed:\n"
        "    Health\n"
        "rule Plant:\n"
        "    each:\n"
        "        Crate\n"
        "    on added Crate:\n"
        "        spawn Tree()\n"
        "rule Mark:\n"
        "    each:\n"
        "        Health\n"
        "    on tick:\n"
        "        add Crate\n");
    INFO(analysis.describe());
    CHECK(analysis.never_destroyed("Tree") == 1);
}

TEST_CASE("Never destroyed: a single template is not warned", "[archetype-reachability][never-destroyed]") {
    const auto analysis = analyze(
        "single trait CursorMark\n"
        "extern event Clicked\n"
        "template Cursor:\n"
        "    CursorMark\n"
        "rule Place:\n"
        "    on Clicked:\n"
        "        spawn Cursor()\n");
    INFO(analysis.describe());
    CHECK(analysis.never_destroyed("Cursor") == 0);
}

TEST_CASE("Never destroyed: teardown does not count as a destroyer", "[archetype-reachability][never-destroyed]") {
    const auto analysis = analyze(
        "event unload\n"
        "template Spark:\n"
        "    Position\n"
        "rule Emit:\n"
        "    on tick:\n"
        "        spawn Spark()\n"
        "rule Clear:\n"
        "    each:\n"
        "        Position\n"
        "    on unload:\n"
        "        destroy\n");
    INFO(analysis.describe());
    CHECK(analysis.never_destroyed("Spark") == 1);
}

TEST_CASE("Never destroyed: destroying an unknown handle silences it", "[archetype-reachability][never-destroyed]") {
    const auto analysis = analyze(
        "extern event Kill:\n"
        "    target: entity_id\n"
        "template Spark:\n"
        "    Position\n"
        "rule Emit:\n"
        "    on tick:\n"
        "        spawn Spark()\n"
        "rule KillIt:\n"
        "    on Kill:\n"
        "        destroy Kill.target\n");
    INFO(analysis.describe());
    CHECK(analysis.never_destroyed("Spark") == 0);
}

TEST_CASE("Never destroyed: destroying another entity's self does not reach it",
          "[archetype-reachability][never-destroyed]") {
    const auto analysis = analyze(
        "template Spark:\n"
        "    Position\n"
        "entity Box:\n"
        "    Crate\n"
        "rule Emit:\n"
        "    on tick:\n"
        "        spawn Spark()\n"
        "rule Smash:\n"
        "    each:\n"
        "        Crate\n"
        "    on tick:\n"
        "        destroy\n");
    INFO(analysis.describe());
    CHECK(analysis.never_destroyed("Spark") == 1);
}

TEST_CASE("Never destroyed: a reachable world restore destroys every entity",
          "[archetype-reachability][never-destroyed]") {
    const std::string body =
        "event RestoreRequested\n"
        "template Spark:\n"
        "    Position\n"
        "rule Emit:\n"
        "    on tick:\n"
        "        spawn Spark()\n"
        "rule Reload:\n"
        "    on frame:\n"
        "        emit RestoreRequested\n";
    const auto restoring = analyze(body, "std.persistence");
    INFO(restoring.describe());
    CHECK(restoring.never_destroyed("Spark", "std.persistence") == 0);
    // Only the standard library's restore request replaces the world.
    CHECK(analyze(body).never_destroyed("Spark") == 1);
}

namespace {

// Each rule counts per right binding, which alone does not show the order of spawns.
std::size_t older_order_errors(const std::string& left,
                               const std::string& right,
                               const std::string& predicate = "older(a, b)",
                               const std::string& gem_extra = "") {
    const auto analysis = analyze(
        "pub extern func older(a: entity_id, b: entity_id) bool\n"
        "trait Gold\n"
        "trait Ruby\n"
        "trait Pickup:\n"
        "    var value: int = 0\n"
        "template Coin:\n"
        "    Pickup\n"
        "    Gold\n"
        "template Gem:\n"
        "    Pickup\n"
        "    Ruby\n" +
            spawners(gem_extra) + pair_rule("a: " + left, "b: " + right,
                                            "    where: " + predicate +
                                                "\n    reduce per b:\n        n = count()\n    on tick:\n"
                                                "        b[Pickup].value = n\n"),
        "std.core");
    INFO(analysis.describe());
    CHECK(analysis.error_count() ==
          static_cast<std::size_t>(analysis.has("is observable by 'std.core.Read/on std.core.tick'")));
    return analysis.error_count();
}

}  // namespace

TEST_CASE("Reachability: older observes the order of spawns across its bindings",
          "[archetype-reachability][spawn-order]") {
    CHECK(older_order_errors("Pickup", "Pickup") == 1);
    CHECK(older_order_errors("Gold", "Pickup, Ruby") == 1);
    CHECK(older_order_errors("Ruby", "Pickup, Gold") == 1);
    CHECK(older_order_errors("Gold", "Pickup, Gold") == 0);
    CHECK(older_order_errors("Pickup", "Pickup", "a != b") == 0);
    CHECK(older_order_errors("Pickup", "Pickup", "older(a, b)", "    after:\n        SpawnCoins\n") == 0);
}

TEST_CASE("Never destroyed: destroying an ancestor silences it", "[archetype-reachability][never-destroyed]") {
    const auto analysis = analyze(
        "template Spark(owner: entity_id):\n"
        "    Position\n"
        "    Parent:\n"
        "        parent = owner\n"
        "entity Box:\n"
        "    Crate\n"
        "rule Emit:\n"
        "    each:\n"
        "        Crate\n"
        "    on tick:\n"
        "        spawn Spark(owner = self)\n"
        "rule Smash:\n"
        "    each:\n"
        "        Crate\n"
        "    after: Emit\n"
        "    on tick:\n"
        "        destroy\n");
    INFO(analysis.describe());
    CHECK(analysis.never_destroyed("Spark") == 0);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity,bugprone-unchecked-optional-access)
