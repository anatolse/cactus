// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "common/error_reporter.hpp"
#include "frontend/archetype_reachability.hpp"
#include "frontend/field_folds.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parallel_batches.hpp"
#include "frontend/parser.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

using namespace cactus;

namespace {

const std::string kPrelude =
    "extern event frame:\n"
    "    dt: float\n"
    "phase fixed_tick:\n"
    "    from:\n"
    "        frame\n"
    "trait Unit:\n"
    "    let id: int = 0\n"
    "    var x: int = 0\n"
    "    var flag: bool = false\n"
    "trait Mark:\n"
    "    var color: int = 0\n"
    "    var visible: bool = true\n"
    "    var level: int = 0\n"
    "trait Known\n"
    "trait Red\n"
    "trait Timer:\n"
    "    var left: int = 0\n";

struct Analysis {
    std::unique_ptr<ProgramNode> ast;
    DecoratedProgram program;
    FieldFolds folds;

    // The rules of each fold, in member order.
    [[nodiscard]] std::vector<std::vector<std::string>> members() const {
        std::vector<std::vector<std::string>> result;
        for (const auto& fold : folds.folds) {
            auto& names = result.emplace_back();
            for (const auto& member : fold.members) {
                names.push_back(member.rule.local_name);
            }
        }
        return result;
    }

    [[nodiscard]] std::string left_out(const std::string& rule) const {
        for (const auto& [handler, reason] : folds.left_out) {
            if (handler.rule.local_name == rule) {
                return reason;
            }
        }
        return {};
    }
};

Analysis analyze(const std::string& body, bool parallel = false, const ReachabilityOptions& options = {}) {
    Analysis analysis;
    ErrorReporter errors;
    Lexer lexer("module game\n" + kPrelude + body, "game.cactus", errors);
    Parser parser(lexer.tokenize(), errors);
    analysis.ast = std::make_unique<ProgramNode>(parser.parse_program());
    REQUIRE_FALSE(errors.has_errors());
    SemanticAnalyzer analyzer(errors);
    analysis.program = analyzer.analyze(*analysis.ast);
    for (const auto& diagnostic : errors.diagnostics()) {
        INFO(diagnostic.message);
        CHECK(diagnostic.level != DiagnosticLevel::Error);
    }
    // Programs with no spawn reach no entity; their domains prove nothing.
    ErrorReporter reach_errors;
    derive_archetype_reachability(analysis.program, reach_errors, options);
    if (parallel) {
        analysis.program.parallel_handlers = plan_parallel_handlers(analysis.program);
    }
    const auto& program = analysis.program;
    const auto trait    = [&](const SymbolId& symbol) -> const ResolvedTrait* {
        const auto it = program.traits.find(symbol.local_name);
        return it == program.traits.end() ? nullptr : &it->second;
    };
    const auto relation = [&](const SymbolId& symbol) -> const ResolvedRelation* {
        const auto it = program.relations.find(symbol.local_name);
        return it == program.relations.end() ? nullptr : &it->second;
    };
    analysis.folds = field_folds(program, trait, handler_lookups(program, relation));
    return analysis;
}

std::string rule(const std::string& name, const std::string& each, const std::string& after, const std::string& body) {
    return "rule " + name + ":\n    each: " + each + "\n" + (after.empty() ? "" : "    after: " + after + "\n") +
           "    on fixed_tick:\n" + body;
}

}  // namespace

TEST_CASE("field folds: layered overwrites form one fold", "[field-folds]") {
    const auto analysis = analyze(rule("Base", "Mark as m, Unit as u", "", "        m.color = u.x\n") +
                                  rule("Owner", "Mark as m, Red", "Base", "        m.color = 2\n") +
                                  rule("Room", "Mark as m, Known", "Owner", "        m.color = 3\n"));
    CHECK(analysis.members() == std::vector<std::vector<std::string>>{{"Base", "Owner", "Room"}});
    REQUIRE(analysis.folds.folds.size() == 1);
    CHECK(fold_fields_spelling(analysis.folds.folds.front()) == "Mark.color");
}

TEST_CASE("field folds: hide then show by joins form one fold", "[field-folds]") {
    const auto analysis = analyze(rule("Hide", "Mark as m", "", "        m.visible = false\n") +
                                  rule("Show", "Mark as m, Known", "Hide", "        m.visible = true\n"));
    CHECK(analysis.members() == std::vector<std::vector<std::string>>{{"Hide", "Show"}});
}

TEST_CASE("field folds: commuting joins form one fold", "[field-folds]") {
    const auto analysis = analyze(rule("Lit", "Mark as m, Known", "", "        m.visible = true\n") +
                                  rule("Flagged", "Mark as m, Unit as u", "", "        m.visible = m.visible or u.flag\n"));
    REQUIRE(analysis.folds.folds.size() == 1);
    CHECK(analysis.folds.folds.front().members.size() == 2);
}

TEST_CASE("field folds: disjoint targets are one fold", "[field-folds]") {
    const auto analysis = analyze(rule("Reds", "Mark as m, Red", "", "        m.color = 1\n") +
                                  rule("Knowns", "Mark as m, Known", "Reds", "        m.color = 2\n"));
    CHECK(analysis.members() == std::vector<std::vector<std::string>>{{"Reds", "Knowns"}});
}

TEST_CASE("field folds: a reader between two writers cuts the fold", "[field-folds]") {
    const auto analysis = analyze(rule("Base", "Mark as m", "", "        m.color = 1\n") +
                                  rule("Look", "Mark as m", "Base", "        m.level = m.color * 2\n") +
                                  rule("Top", "Mark as m, Red", "Look", "        m.color = 5\n"));
    CHECK(analysis.folds.folds.empty());
    CHECK(analysis.left_out("Top") == "`Look` reads `Mark.color` between two of its writers");
}

TEST_CASE("field folds: an input written after the fold starts cuts it", "[field-folds]") {
    const auto analysis = analyze(rule("Base", "Mark as m", "", "        m.color = 1\n") +
                                  rule("Move", "Unit as u", "Base", "        u.x = u.id\n") +
                                  rule("Top", "Mark as m, Unit as u", "Move", "        m.color = u.x\n"));
    CHECK(analysis.folds.folds.empty());
    CHECK(analysis.left_out("Base") == "`Move` writes `Unit.x`, which `Top` reads, after the fold starts");
}

TEST_CASE("field folds: an input written before the fold starts keeps it", "[field-folds]") {
    const auto analysis = analyze(rule("Move", "Unit as u", "", "        u.x = u.id\n") +
                                  rule("Base", "Mark as m", "Move", "        m.color = 1\n") +
                                  rule("Top", "Mark as m, Unit as u", "Base", "        m.color = u.x\n"));
    CHECK(analysis.members() == std::vector<std::vector<std::string>>{{"Base", "Top"}});
}

TEST_CASE("field folds: an accumulation is in no fold", "[field-folds]") {
    const auto analysis = analyze(rule("Count", "Timer as t", "", "        t.left -= 1\n") +
                                  rule("Reset", "Timer as t", "Count", "        t.left = 3\n"));
    CHECK(analysis.folds.folds.empty());
    CHECK(analysis.folds.left_out.empty());
}

TEST_CASE("field folds: a rule writing two fields merges two folds", "[field-folds]") {
    const auto analysis = analyze(rule("Paint", "Mark as m", "", "        m.color = 1\n") +
                                  rule("Room", "Mark as m, Known", "Paint", "        m.color = 2\n        m.visible = true\n") +
                                  rule("Hide", "Mark as m, Red", "Room", "        m.visible = false\n"));
    CHECK(analysis.members() == std::vector<std::vector<std::string>>{{"Paint", "Room", "Hide"}});
    REQUIRE(analysis.folds.folds.size() == 1);
    CHECK(fold_fields_spelling(analysis.folds.folds.front()) == "Mark.color, Mark.visible");
}

TEST_CASE("field folds: a lone writer is no fold", "[field-folds]") {
    const auto analysis = analyze(rule("Paint", "Mark as m", "", "        m.color = 1\n"));
    CHECK(analysis.folds.folds.empty());
    CHECK(analysis.folds.left_out.empty());
}

TEST_CASE("field folds: a writer in a parallel level is no member", "[field-folds]") {
    const auto source = rule("Base", "Mark as m", "", "        m.color = 1\n") +
                        rule("Count", "Timer as t", "", "        t.left = 3\n") +
                        rule("Top", "Mark as m, Red", "Base", "        m.color = 2\n");
    CHECK(analyze(source).members() == std::vector<std::vector<std::string>>{{"Base", "Top"}});
    const auto parallel = analyze(source, true);
    REQUIRE(parallel.program.parallel_handlers->level_of(parallel.program.execution_graph.handlers.front().identity) !=
            nullptr);
    CHECK(parallel.folds.folds.empty());
}

TEST_CASE("field folds: writers whose targets share no entity form separate folds", "[field-folds]") {
    const auto analysis = analyze("template RedPin:\n    Mark\n    Red\n"
                                  "template KnownPin:\n    Mark\n    Known\n"
                                  "rule Fill:\n    on frame:\n        spawn RedPin()\n        spawn KnownPin()\n" +
                                  rule("RedBase", "Mark as m, Red", "", "        m.color = 1\n") +
                                  rule("KnownBase", "Mark as m, Known", "RedBase", "        m.color = 2\n") +
                                  rule("Peek", "Mark as m, Known", "KnownBase", "        m.level = m.color\n") +
                                  rule("KnownTop", "Mark as m, Known", "Peek", "        m.color = 3\n") +
                                  rule("RedTop", "Mark as m, Red", "KnownTop", "        m.color = 4\n"));
    REQUIRE(analysis.program.reachability.derived);
    CHECK(analysis.members() == std::vector<std::vector<std::string>>{{"RedBase", "RedTop"}});
    CHECK(analysis.left_out("KnownTop") == "`Peek` reads `Mark.color` between two of its writers");
}

TEST_CASE("field folds: a trait widened in one origin does not join another origin's fold", "[field-folds]") {
    // Blobs pass the bound through independent self-added traits, so some of them are widened there.
    const auto source =
        "trait Wet\ntrait Hot\n"
        "template Blob:\n    Mark\n    Unit\n"
        "template KnownPin:\n    Mark\n    Known\n"
        "rule Fill:\n    on frame:\n        spawn Blob()\n        spawn KnownPin()\n" +
        rule("AddRed", "Unit", "", "        add Red\n") + rule("AddWet", "Unit", "", "        add Wet\n") +
        rule("AddHot", "Unit", "", "        add Hot\n") +
        rule("RedBase", "Mark as m, Red", "", "        m.color = 1\n") +
        rule("KnownBase", "Mark as m, Known", "RedBase", "        m.color = 2\n") +
        rule("Move", "Unit as u", "KnownBase", "        u.x = u.id\n") +
        rule("KnownTop", "Mark as m, Known", "Move", "        m.color = 3\n") +
        rule("RedTop", "Mark as m, Red, Unit as u", "KnownTop", "        m.color = u.x\n");
    const auto analysis = analyze(source, false, ReachabilityOptions{.widening_bound = 4});
    REQUIRE_FALSE(analysis.program.reachability.widened_traits.empty());
    CHECK(analysis.members() == std::vector<std::vector<std::string>>{{"KnownBase", "KnownTop"}});
    CHECK(analysis.left_out("RedTop") == "`Move` writes `Unit.x`, which `RedTop` reads, after the fold starts");
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access)
