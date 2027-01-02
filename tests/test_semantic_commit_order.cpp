// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "common/error_reporter.hpp"
#include "frontend/archetype_reachability.hpp"
#include "frontend/lexer.hpp"
#include "frontend/module_artifact.hpp"
#include "frontend/parser.hpp"
#include "frontend/program_linker.hpp"
#include "frontend/semantic_analyzer.hpp"
#include "linked_program.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace cactus;
namespace fs = std::filesystem;

namespace {

const std::string kPhase =
    "extern event frame:\n"
    "    dt: float\n"
    "phase tick:\n"
    "    from:\n"
    "        frame\n";

struct Analysis {
    std::unique_ptr<ProgramNode> ast;
    DecoratedProgram program;
    std::vector<Diagnostic> diagnostics;

    [[nodiscard]] std::string text() const {
        std::string all;
        for (const auto& diagnostic : diagnostics) {
            all += diagnostic.message + "\n";
        }
        return all;
    }
    [[nodiscard]] std::size_t errors() const {
        return static_cast<std::size_t>(
            std::ranges::count(diagnostics, DiagnosticLevel::Error, &Diagnostic::level));
    }
    [[nodiscard]] bool conflict(const std::string& one, const std::string& two) const {
        return std::ranges::any_of(diagnostics, [&](const Diagnostic& diagnostic) {
            const auto between = [&](const std::string& first, const std::string& second) {
                return diagnostic.message.starts_with("unorientable conflict between 'game." + first + "/") &&
                       diagnostic.message.contains("' and 'game." + second + "/");
            };
            return between(one, two) || between(two, one);
        });
    }
    [[nodiscard]] const HandlerContract& contract(const std::string& rule) const {
        const auto found = std::ranges::find_if(program.execution_graph.handlers, [&](const HandlerNode& handler) {
            return handler.identity.rule.local_name == rule;
        });
        REQUIRE(found != program.execution_graph.handlers.end());
        return found->contract;
    }
    [[nodiscard]] SureEnds sure_ends(const std::string& rule) const {
        const auto& commands = contract(rule).commands;
        const auto row       = std::ranges::find_if(commands, [](const InferredHandlerCommand& command) {
            return command.kind == HandlerCommandKind::Add && command.target->kind == SymbolKind::Relation;
        });
        REQUIRE(row != commands.end());
        return row->sure_ends;
    }
};

Analysis analyze_module(const std::string& source, const ModuleImports& imports) {
    Analysis analysis;
    ErrorReporter errors;
    Lexer lexer(source, "game.cactus", errors);
    Parser parser(lexer.tokenize(), errors);
    analysis.ast = std::make_unique<ProgramNode>(parser.parse_program());
    INFO((errors.diagnostics().empty() ? std::string{} : errors.diagnostics().front().message));
    REQUIRE_FALSE(errors.has_errors());
    SemanticAnalyzer analyzer(errors);
    analysis.program = analyzer.analyze(*analysis.ast, imports);
    if (!errors.has_errors()) {
        derive_archetype_reachability(analysis.program, errors);
    }
    analysis.diagnostics = errors.diagnostics();
    return analysis;
}

Analysis analyze(const std::string& body) {
    return analyze_module("module game\n" + kPhase + body, {});
}

// Each program holds rules One and Two; both declaration orders must agree.
void check_conflict(const std::string& prelude,
                    const std::string& one,
                    const std::string& two,
                    const std::vector<std::string>& named) {
    for (const auto& rules : {one + two, two + one}) {
        const auto analysis = analyze(prelude + rules);
        INFO(rules << analysis.text());
        CHECK(analysis.errors() == 1);
        CHECK(analysis.conflict("One", "Two"));
        CHECK(analysis.text().contains("after: One/"));
        CHECK(analysis.text().contains("after: Two/"));
        for (const auto& part : named) {
            CHECK(analysis.text().contains(part));
        }
    }
}

void check_free(const std::string& program) {
    const auto analysis = analyze(program);
    INFO(program << analysis.text());
    CHECK(analysis.errors() == 0);
}

std::string rule(const std::string& name, const std::string& body, const std::string& clauses = {}) {
    return "rule " + name + ":\n" + clauses + "    on tick:\n" + body;
}

const std::string kAfterOne = "    after: One\n";

const std::string kNodes =
    "trait Node\n"
    "trait Left\n"
    "trait Right\n"
    "trait Aim:\n"
    "    let at: entity_id\n"
    "relation Link:\n    from: Node\n    to: Node\n"
    "relation Near:\n    from: Node\n    to: Node\n"
    "relation Weight:\n    from: Node\n    to: Node\n    let w: int = 0\n"
    "entity A:\n    Node\n    Left\n"
    "entity B:\n    Node\n    Right\n"
    "entity C:\n    Left\n    Aim:\n        at = A\n";

}  // namespace

// ── Rows of one relation ─────────────────────────────────────────────────────

TEST_CASE("Two adds of rows to one relation need an order", "[commit-order]") {
    check_conflict(kNodes,
                   rule("One", "        add Link(A, A)\n"),
                   rule("Two", "        add Link(B, B)\n"),
                   {"commands game.Link: add / add"});
    check_conflict(kNodes,
                   rule("One", "        add Weight(A, A):\n            w = 1\n"),
                   rule("Two", "        add Weight(B, B):\n            w = 2\n"),
                   {"commands game.Weight: add / add"});
    // The selections share no entity, and the rows still land in one table.
    check_conflict(kNodes,
                   rule("One", "        add Link(self, self)\n", "    each: Node, Left\n"),
                   rule("Two", "        add Link(self, self)\n", "    each: Node, Right\n"),
                   {"commands game.Link: add / add"});
}

TEST_CASE("Rows of two relations and ordered rows are free", "[commit-order]") {
    check_free(kNodes + rule("One", "        add Link(A, A)\n") + rule("Two", "        add Near(B, B)\n"));
    check_free(kNodes + rule("One", "        add Link(A, A)\n") + rule("Two", "        add Link(B, B)\n", kAfterOne));
    check_free(kNodes + rule("One", "        remove Link(A, A)\n") + rule("Two", "        remove Link(B, B)\n"));
}

// ── End traits ───────────────────────────────────────────────────────────────

TEST_CASE("A row add needs an order against an add of its end trait", "[commit-order]") {
    check_conflict(kNodes,
                   rule("One", "        add Node to C\n"),
                   rule("Two", "        add Link(C, B)\n"),
                   {"commands game.Node", "add game.Link"});
    // Another selection adds the trait to its own row.
    check_conflict(kNodes,
                   rule("One", "        add Node to self\n", "    each: Aim\n"),
                   rule("Two", "        add Link(self, C)\n", "    each: Right, Node\n"),
                   {"commands game.Node"});
    // An `entity_id` value proves nothing.
    check_conflict(kNodes,
                   rule("One", "        add Node to C\n"),
                   rule("Two", "        add Link(self, C[Aim].at)\n", "    each: Node\n"),
                   {"commands game.Node"});
}

TEST_CASE("A sure end needs no order while nothing takes its trait away", "[commit-order]") {
    const auto gives  = rule("One", "        add Node to C\n");
    const auto pairs  = rule("Two",
                            "        add Link(a, b)\n",
                            "    pairs:\n        a: Node\n        b: Node\n    where: a != b\n");
    const auto rows   = rule("Two", "        add Near(row.to, row.from)\n", "    each: Link as row\n");
    const auto keeps  = "group facts:\n    phase: tick\nrule Two:\n    pairs:\n        a: Node\n        b: Node\n    group: facts\n    keep Near(a, b)\n";
    const auto shadow = rule("Two",
                             "        let a = C[Aim].at\n        add Link(a, b)\n",
                             "    pairs:\n        a: Node\n        b: Node\n");
    const auto loses  = rule("Three", "        remove Node from B\n", "    after:\n        One\n        Two\n");
    for (const auto& two : {pairs, rows, std::string(keeps)}) {
        check_free(kNodes + gives + two);
        const auto lost = analyze(kNodes + gives + two + loses);
        INFO(two << lost.text());
        CHECK(lost.conflict("One", "Two"));
    }
    const auto rebound = analyze(kNodes + gives + shadow);
    INFO(rebound.text());
    CHECK(rebound.conflict("One", "Two"));
}

TEST_CASE("Loss of an end is free against a row add", "[commit-order]") {
    check_free(kNodes + rule("One", "        remove Node from A\n") + rule("Two", "        add Link(A, B)\n"));
    check_free(kNodes + rule("One", "        destroy A\n") + rule("Two", "        add Link(A, B)\n"));
}

// ── Range containers ─────────────────────────────────────────────────────────

namespace {

const std::string kBoard =
    "trait Parent:\n    let parent: entity_id\n"
    "trait Board:\n    let size: int = 4\n"
    "trait Spot:\n    let board: entity_id\n    let x: int in range(0, board[Board].size)\n"
    "trait Piece\n"
    "entity Field:\n    Board\n"
    "entity Token:\n    Piece\n"
    "entity Other:\n    Piece\n";
const std::string kPlace = "        add Spot to Token:\n            board = Field\n            x = 3\n";

}  // namespace

TEST_CASE("A ranged add needs an order against the loss of its container", "[commit-order]") {
    check_conflict(kBoard,
                   rule("One", kPlace),
                   rule("Two", "        destroy Field\n"),
                   {"commands game.Board", "add game.Spot", "destroy"});
    check_conflict(kBoard,
                   rule("One", kPlace),
                   rule("Two", "        remove Board from Field\n"),
                   {"commands game.Board", "add game.Spot", "remove"});
    check_conflict(kBoard,
                   rule("One", "        add Spot to self:\n            board = Field\n            x = 3\n", "    each: Piece\n"),
                   rule("Two", "        destroy self\n", "    each: Board\n"),
                   {"commands game.Board"});
    check_conflict(kBoard + "template Cell:\n    Spot:\n        board = Field\n        x = 1\n",
                   rule("One", "        spawn Cell()\n"),
                   rule("Two", "        destroy Field\n"),
                   {"commands game.Board", "spawn", "destroy"});
    // A recipient that only an event names can be any entity.
    check_conflict(kBoard,
                   rule("One", kPlace),
                   "extern rule Two:\n    on tick:\n        commands:\n            destroy\n",
                   {"commands game.Board"});
    check_conflict(kBoard + "group facts:\n    phase: tick\n",
                   "rule One:\n    each: Piece\n    group: facts\n    keep Spot:\n        board = Field\n        x = 3\n",
                   rule("Two", "        destroy Field\n"),
                   {"commands game.Board"});
}

TEST_CASE("A container can die with its parent", "[commit-order]") {
    const auto rules = rule("One", kPlace) + rule("Two", "        destroy Other\n");
    check_free(kBoard + rules);
    const auto analysis =
        analyze(kBoard + "entity Small:\n    Board\n    Parent:\n        parent = Other\n" + rules);
    INFO(analysis.text());
    CHECK(analysis.conflict("One", "Two"));
}

TEST_CASE("A ranged add is free against what cannot touch a container", "[commit-order]") {
    check_free(kBoard + rule("One", kPlace) + rule("Two", "        destroy self\n", "    each: Piece\n    without: Spot\n"));
    check_free(kBoard + rule("One", kPlace) + rule("Two", "        remove Piece from Other\n"));
    check_free(kBoard + rule("One", kPlace) + rule("Two", "        destroy Field\n", kAfterOne));
    check_free(kBoard + rule("One", kPlace) + rule("Two", "        add Board to Other\n"));
}

// ── Two runs of one handler ──────────────────────────────────────────────────

TEST_CASE("Two runs of one handler follow the command rules", "[commit-order]") {
    const auto runs = [](const std::string& prelude, const std::string& body, const std::string& clauses = {}) {
        return analyze(prelude + "event Act:\n    flag: bool\n" +
                       rule("One", "        emit Act:\n            flag = true\n") +
                       rule("Two", "        emit Act:\n            flag = false\n", clauses) +
                       "rule Do:\n    on Act as act:\n" + body);
    };
    const std::string choose = "        if act.flag:\n    ";
    const std::string rest   = "        else:\n    ";
    const std::vector<std::pair<std::string, std::string>> bodies{
        {kNodes, choose + "        add Link(A, A)\n" + rest + "        add Link(B, B)\n"},
        {kNodes, choose + "        add Node to C\n" + rest + "        add Link(C, B)\n"},
        {kBoard,
         choose + "        add Spot to Token:\n                board = Field\n                x = 3\n" + rest +
             "        destroy Field\n"},
        {"trait Coin\ntemplate Gold:\n    Coin\n", "        spawn Gold()\n"},
    };
    for (const auto& [prelude, body] : bodies) {
        const auto race = runs(prelude, body);
        INFO(body << race.text());
        CHECK(race.conflict("One", "Two"));
        CHECK(race.text().contains("game.Do/on game.Act"));
        const auto ordered = runs(prelude, body, kAfterOne);
        INFO(ordered.text());
        CHECK(ordered.errors() == 0);
    }
}

TEST_CASE("One sender needs no order for its own spawns", "[commit-order]") {
    check_free(
        "trait Coin\ntemplate Gold:\n    Coin\nevent Make\n" + rule("One", "        emit Make\n        emit Make\n") +
        "rule Do:\n    on Make:\n        spawn Gold()\n");
}

// ── Merged deliveries ────────────────────────────────────────────────────────

namespace {

// OnMark feeds its own cause back through Pulse, so Loop's route to it is delayed.
std::string merged_program(const std::string& paint_clauses, const std::string& other) {
    return "trait Mark\ntrait Blue\ntrait Log:\n    var last: int = 0\n"
           "entity Target:\n    Log\n"
           "event Pulse\nevent Extra\n" +
           rule("Send", "        emit Pulse to Target\n        emit Extra to Target\n") +
           "rule Loop:\n    each: Log\n    on Pulse:\n        add Mark\n"
           "rule Paint:\n    each: Log\n" +
           paint_clauses + "    on Pulse:\n        add Blue\n" + other +
           "rule OnMark:\n    each: Log as log\n    on added Mark:\n        log.last = 1\n        emit Pulse to Target\n"
           "rule OnBlue:\n    each: Log as log\n    on added Blue:\n        log.last = 2\n";
}

const std::string kOtherCause = "rule Other:\n    each: Log\n    on Extra:\n        add Mark\n";

}  // namespace

TEST_CASE("Another cause can make a delayed delivery immediate", "[commit-order]") {
    const auto race = analyze(merged_program("", kOtherCause));
    INFO(race.text());
    CHECK(race.conflict("Loop", "Paint"));
    for (const auto* part : {"added game.Mark (merged)", "added game.Blue", "game.Log.last"}) {
        CHECK(race.text().contains(part));
    }
    for (const auto* order : {"    after: Loop\n", "    before: Loop\n"}) {
        const auto ordered = analyze(merged_program(order, kOtherCause));
        INFO(ordered.text());
        CHECK(ordered.errors() == 0);
    }
}

TEST_CASE("Without another cause a delayed delivery stays delayed", "[commit-order]") {
    const auto alone = analyze(merged_program("", ""));
    INFO(alone.text());
    CHECK(alone.errors() == 0);
}

// ── Contracts and queries ────────────────────────────────────────────────────

TEST_CASE("Contracts record which row ends surely carry their trait", "[commit-order][handler-contracts]") {
    const auto ends = [](const std::string& body, const std::string& clauses = {}) {
        const auto analysis = analyze(kNodes + rule("R", body, clauses));
        INFO(analysis.text());
        REQUIRE(analysis.errors() == 0);
        return analysis.sure_ends("R");
    };
    const std::string pairs = "    pairs:\n        a: Node\n        b: Left\n";
    CHECK(ends("        add Link(a, b)\n", pairs) == SureEnds{.from = true, .to = false});
    CHECK(ends("        add Link(self, A)\n", "    each: Node\n") == SureEnds{.from = true, .to = false});
    CHECK(ends("        add Link(self, self)\n", "    each: Left\n") == SureEnds{});
    CHECK(ends("        add Link(row.from, row.to)\n", "    each: Near as row\n") == SureEnds{.from = true, .to = true});
    CHECK(ends("        add Link(self, C[Aim].at)\n", "    each: Node\n") == SureEnds{.from = true, .to = false});
    CHECK(ends("        add Link(a, a)\n        add Link(b, a)\n", pairs) == SureEnds{.from = false, .to = true});
    CHECK(ends("        add Link(b, a)\n        add Link(a, a)\n", pairs) == SureEnds{.from = false, .to = true});
    CHECK(ends("        for a in [C[Aim].at]:\n            add Link(a, b)\n", pairs) == SureEnds{});

    const auto keep =
        analyze(kNodes + "group facts:\n    phase: tick\nrule R:\n    each: Link as row\n    group: facts\n    keep Near(row.to, row.from)\n");
    INFO(keep.text());
    CHECK(keep.sure_ends("R") == SureEnds{.from = true, .to = true});
}

namespace {

const std::string kPickups =
    "trait Pickup\ntrait Crate\n"
    "template Coin:\n    Pickup\n"
    "template Gem:\n    Pickup\n    Crate\n"
    "entity Bag:\n    Crate\n";

// The natives under test, declared as the stdlib declares them.
Analysis analyze_with_natives(const std::string& body) {
    static const ModuleImports imports = [] {
        ModuleImports result;
        for (const auto& [alias, module, source] :
             {std::tuple{"ui", "std.ui",
                         "module std.ui\npub trait Node:\n    var z_index: int = 0\n"
                         "pub extern func stacking_order(of: entity_id) int\n"},
              std::tuple{"physics", "std.physics.flat",
                         "module std.physics.flat\n"
                         "pub extern func query_overlap_all(subject: entity_id, mask: int, exclude: entity_id) "
                         "list[entity_id]\n"}}) {
            const auto native = analyze_module(source, {});
            result.add(alias, ModuleArtifact::extract_pub_symbols(module, native.program));
        }
        return result;
    }();
    return analyze_module("module game\nuse std.ui as ui\nuse std.physics.flat as physics\n" + kPhase + kPickups + body,
                          imports);
}

const std::string kOverlaps = "physics.query_overlap_all(Bag, 1, Bag)";

std::string spawners(const std::string& second = "Gem", const std::string& clauses = {}) {
    return rule("One", "        spawn Coin()\n") + rule("Two", "        spawn " + second + "()\n", clauses);
}

}  // namespace

TEST_CASE("Contracts record natives that see creation order", "[commit-order][handler-contracts]") {
    const auto queries = [](const std::string& body) {
        const auto analysis = analyze_with_natives(rule("R", body));
        INFO(analysis.text());
        REQUIRE(analysis.errors() == 0);
        std::vector<std::string> found;
        for (const auto& query : analysis.contract("R").ordered_queries) {
            auto text = query.callee.local_name;
            for (const auto& trait : query.visited) {
                text += " " + trait.local_name;
            }
            found.push_back(std::move(text));
        }
        return found;
    };
    using Found = std::vector<std::string>;
    CHECK(queries("        let n = ui.stacking_order(Bag)\n") == Found{"stacking_order Node"});
    CHECK(queries("        for e in " + kOverlaps + ":\n            destroy e\n") == Found{"query_overlap_all"});
    CHECK(queries("        let a = " + kOverlaps + "\n        let b = " + kOverlaps + "\n") ==
          Found{"query_overlap_all"});
    CHECK(queries("        let alive = exists(Bag)\n").empty());
}

TEST_CASE("The contract of a draw order holds what it reads", "[commit-order][handler-contracts]") {
    const auto analysis = analyze_with_natives(rule("R", "        let n = ui.stacking_order(Bag)\n"));
    INFO(analysis.text());
    REQUIRE(analysis.errors() == 0);
    const auto& contract = analysis.contract("R");
    const auto node      = make_symbol_id(SymbolKind::Trait, "std.ui", "Node");
    CHECK(contract.observed_membership.contains(node));
    CHECK(field_access(contract.read_fields, node).covers("z_index"));
    CHECK(contract.effects == std::unordered_set<std::string>{"world"});
    CHECK(contract.effect_acts.empty());
}

TEST_CASE("A change of the draw order runs before its reader", "[commit-order][handler-contracts]") {
    const auto look   = rule("Look", "        let n = ui.stacking_order(Bag)\n");
    for (const auto& change : {rule("Change", "        node.z_index += 1\n", "    each: ui.Node as node\n"),
                               rule("Change", "        project ui.Node\n", "    each: Crate\n")}) {
        for (const auto& program : {change + look, look + change}) {
            const auto analysis = analyze_with_natives("entity Shelf:\n    ui.Node\n" + program);
            INFO(program << analysis.text());
            REQUIRE(analysis.errors() == 0);
            CHECK(std::ranges::any_of(analysis.program.execution_graph.schedule_edges, [](const ScheduleEdge& edge) {
                return edge.before.rule.local_name == "Change" && edge.after.rule.local_name == "Look";
            }));
        }
    }
}

TEST_CASE("Ordered natives survive the module artifact", "[commit-order][artifact]") {
    const auto saved = analyze_with_natives(rule("R", "        let n = ui.stacking_order(Bag)\n"));
    REQUIRE(saved.errors() == 0);
    const auto dir = fs::path(CACTUS_TEST_BINARY_DIR) / "commit_order_artifact";
    ErrorReporter errors;
    ModuleArtifact artifact(errors);
    REQUIRE(artifact.save(saved.program, "game", dir));
    std::string name;
    const auto loaded = artifact.load(dir / "game.cmod", name);
    std::error_code ec;
    fs::remove_all(dir, ec);
    REQUIRE(loaded.has_value());
    const auto reader = std::ranges::find(loaded->execution_graph.handlers, "R", [](const HandlerNode& handler) {
        return handler.identity.rule.local_name;
    });
    REQUIRE(reader != loaded->execution_graph.handlers.end());
    CHECK(reader->contract.ordered_queries == saved.contract("R").ordered_queries);
}

TEST_CASE("Two senders to a handler that spawns through a native need an order", "[commit-order][spawn-order]") {
    const auto program = [](const std::string& clauses) {
        return analyze_module(
            "module std.editor\n" + kPhase +
                "pub extern func spawn_template(template_name: string, position_2d: vec2, position_3d: vec3) entity_id\n"
                "trait Coin\npub template Gold:\n    Coin\nevent Make\n" +
                rule("One", "        emit Make\n") + rule("Two", "        emit Make\n", clauses) +
                "rule Do:\n    on Make:\n"
                "        let id = spawn_template(\"Gold\", vec2(0.0, 0.0), vec3(0.0, 0.0, 0.0))\n",
            {});
    };
    const auto race = program("");
    INFO(race.text());
    CHECK(race.errors() == 1);
    CHECK(race.text().contains("reaches std.editor.Do/on std.editor.Make"));
    const auto ordered = program(kAfterOne);
    INFO(ordered.text());
    CHECK(ordered.errors() == 0);
}

TEST_CASE("A native makes the order of spawns observable", "[commit-order][spawn-order]") {
    const std::string nodes = "template Panel:\n    ui.Node\ntemplate Label:\n    ui.Node\n    Crate\n";
    const auto panels       = [&](const std::string& clauses) {
        return nodes + rule("One", "        spawn Panel()\n") + rule("Two", "        spawn Label()\n", clauses);
    };
    const std::string draws = "        let n = ui.stacking_order(Bag)\n";
    for (const auto& [free, ordered, body] :
         {std::tuple{spawners(), spawners("Gem", kAfterOne), "        let e = " + kOverlaps + "\n"},
          std::tuple{spawners(), spawners("Gem", kAfterOne), "        for e in " + kOverlaps + ":\n            destroy e\n"},
          std::tuple{panels(""), panels(kAfterOne), draws}}) {
        const auto seen = analyze_with_natives(free + rule("Read", body));
        INFO(body << seen.text());
        CHECK(seen.errors() == 1);
        CHECK(seen.text().contains("the order of spawns by 'game.One/on game.tick' and 'game.Two/on game.tick' is "
                                   "observable by 'game.Read/on game.tick'"));
        const auto fixed = analyze_with_natives(ordered + rule("Read", body));
        INFO(fixed.text());
        CHECK(fixed.errors() == 0);
    }
}

TEST_CASE("A native that visits only one of two spawns keeps them free", "[commit-order][spawn-order]") {
    const auto analysis = analyze_with_natives("template Panel:\n    ui.Node\n" + rule("One", "        spawn Panel()\n") +
                                               rule("Two", "        spawn Coin()\n") +
                                               rule("Read", "        let n = ui.stacking_order(Bag)\n"));
    INFO(analysis.text());
    CHECK(analysis.errors() == 0);
}

// ── Across modules ───────────────────────────────────────────────────────────

TEST_CASE("Commit order is decided for the linked program", "[commit-order][linker][artifact]") {
    const auto dir  = fs::path(CACTUS_TEST_BINARY_DIR) / "commit_order_modules";
    const auto link = [&](const std::string& first, const std::string& second) {
        std::error_code ec;
        fs::remove_all(dir, ec);
        ErrorReporter errors;
        ModuleArtifact artifact(errors);
        std::vector<fs::path> paths;
        std::vector<std::unique_ptr<ProgramNode>> asts;
        ModuleImports imports;
        const auto compile = [&](const std::string& name, const std::string& source) {
            Lexer lexer(source, name + ".cactus", errors);
            Parser parser(lexer.tokenize(), errors);
            asts.push_back(std::make_unique<ProgramNode>(parser.parse_program()));
            SemanticAnalyzer analyzer(errors);
            const auto program = analyzer.analyze(*asts.back(), imports);
            INFO((errors.diagnostics().empty() ? std::string{} : errors.diagnostics().front().message));
            REQUIRE_FALSE(errors.has_errors());
            REQUIRE(artifact.save(program, name, dir));
            paths.push_back(dir / (name + ".cmod"));
            auto symbols = artifact.extract_pub_symbols(paths.back());
            REQUIRE(symbols.has_value());
            return std::move(*symbols);
        };
        auto base = compile("std.core",
                            "module std.core\nextern event frame:\n    dt: float\n"
                            "pub phase tick:\n    from:\n        frame\n"
                            "pub trait Node\npub trait Plain\n"
                            "pub relation Link:\n    from: Node\n    to: Node\n");
        imports.add("std.core", std::move(base));
        (void)compile("one", "module one\nuse std.core\nentity A:\n    Node\n    Plain\nentity C:\n    Plain\n" + first);
        (void)compile("two", "module two\nuse std.core\nentity B:\n    Node\n    Plain\n" + second);
        ProgramLinker linker(errors);
        (void)linker.link(paths);
        std::string text;
        for (const auto& diagnostic : errors.diagnostics()) {
            text += diagnostic.level == DiagnosticLevel::Error ? diagnostic.message + "\n" : "";
        }
        fs::remove_all(dir, ec);
        return text;
    };
    const std::string pairs = "    pairs:\n        a: Node\n        b: Node\n";
    CHECK(link(rule("One", "        add Link(A, A)\n"), rule("Two", "        add Link(B, B)\n"))
              .contains("commands std.core.Link: add / add"));
    CHECK(link(rule("One", "        add Node to C\n"), rule("Two", "        add Link(B, B)\n"))
              .contains("commands std.core.Node"));
    // The sure ends reach the final link through the artifact.
    CHECK(link(rule("One", "        add Node to C\n"), rule("Two", "        add Link(a, b)\n", pairs)) == "");
}

TEST_CASE("A spawn by name needs an order against a destroy of the template's parent", "[commit-order][hierarchy-order]") {
    const auto link = [](const std::string& name, const std::string& template_body, const std::string& clause) {
        const auto linked = cactus_test::link_sources(
            fs::path(CACTUS_TEST_BINARY_DIR) / "semantic_commit_order" / name,
            {{"game",
              "module game\nuse std.core\nuse std.editor as editor\ntrait Tag\nentity Root:\n    Tag\n"
              "pub template Hung:\n    Tag\n" + template_body +
                  "rule Place:\n    on tick:\n"
                  "        let made = editor.spawn_template(\"Hung\", vec2(0.0, 0.0), vec3(0.0, 0.0, 0.0))\n"
                  "rule Delete:\n" + clause + "    on tick:\n        destroy Root\n"}},
            "game");
        return linked.describe();
    };
    const std::string parent = "    Parent:\n        parent = Root\n";
    CHECK(link("race", parent, "").contains("commands std.core.Parent: spawn / destroy"));
    CHECK_FALSE(link("ordered", parent, "    after: Place\n").contains("unorientable"));
    CHECK_FALSE(link("free", "", "").contains("unorientable"));
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
