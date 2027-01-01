// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity,bugprone-unchecked-optional-access)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "common/error_reporter.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <initializer_list>
#include <string>
#include <utility>

using namespace cactus;

namespace {

const std::string kPrelude =
    "pub event tick:\n"
    "    dt: float\n"
    "pub event load\n"
    "event Ping\n"
    "trait Team:\n"
    "    var id: int = 0\n"
    "    var active: bool = true\n"
    "    var total: int = 0\n"
    "    var best: float = 0.0\n"
    "    var crowded: bool = false\n"
    "    var push: vec3 = vec3(0.0, 0.0, 0.0)\n"
    "    var drift: vec2 = vec2(0.0, 0.0)\n"
    "    var gain: float = 1.0\n"
    "    var tint: color = #FFFFFFFF\n"
    "trait Member:\n"
    "    var team: entity_id\n"
    "    var points: int = 0\n"
    "    var speed: float = 0.0\n"
    "    var ready: bool = false\n"
    "    var push: vec3 = vec3(0.0, 0.0, 0.0)\n"
    "    var drift: vec2 = vec2(0.0, 0.0)\n"
    "    var gain: float = 1.0\n"
    "    var tint: color = #FFFFFFFF\n"
    "    var delay: duration = 0s\n"
    "    var label: string = \"\"\n"
    "trait Enemy:\n"
    "    var threat: int = 0\n"
    "trait Stats:\n"
    "    var enemies: int = 0\n"
    "entity Board:\n"
    "    Stats\n";

const std::string kTeamPairs =
    "    pairs:\n"
    "        team:\n"
    "            Team\n"
    "        player:\n"
    "            Member\n";

struct Analysis {
    std::unique_ptr<ProgramNode> ast;
    DecoratedProgram program;
    std::vector<Diagnostic> diagnostics;

    [[nodiscard]] bool has(const std::string& text) const {
        return std::ranges::any_of(diagnostics, [&](const Diagnostic& d) {
            return d.level == DiagnosticLevel::Error && d.message.contains(text);
        });
    }
    [[nodiscard]] bool clean() const {
        return std::ranges::none_of(diagnostics, [](const Diagnostic& d) { return d.level == DiagnosticLevel::Error; });
    }
    [[nodiscard]] const RuleNode& rule(const std::string& name) const {
        for (const auto& decl : ast->declarations) {
            if (const auto* rule = std::get_if<RuleNode>(&decl); rule != nullptr && rule->name == name) {
                return *rule;
            }
        }
        FAIL("no rule named " + name);
        std::unreachable();
    }
    [[nodiscard]] const InferredHandlerContract& contract(const std::string& rule_name) const {
        const auto found = std::ranges::find_if(
            program.handler_contracts, [&](const auto& contract) { return contract.rule.local_name == rule_name; });
        REQUIRE(found != program.handler_contracts.end());
        return *found;
    }
};

std::string describe(const Analysis& analysis) {
    std::string text;
    for (const auto& d : analysis.diagnostics) {
        text += std::to_string(d.location.line) + ": " + d.message + "\n";
    }
    return text;
}

Analysis analyze(const std::string& body) {
    Analysis analysis;
    ErrorReporter errors;
    Lexer lexer("module game\n" + kPrelude + body, "game.cactus", errors);
    Parser parser(lexer.tokenize(), errors);
    analysis.ast = std::make_unique<ProgramNode>(parser.parse_program());
    REQUIRE_FALSE(errors.has_errors());
    SemanticAnalyzer analyzer(errors);
    analysis.program     = analyzer.analyze(*analysis.ast);
    analysis.diagnostics = errors.diagnostics();
    return analysis;
}

std::string reduce_rule(const std::string& header, const std::string& reduce_lines, const std::string& handler_lines,
                        const std::string& where_lines) {
    return "rule TeamScore:\n" + kTeamPairs + (where_lines.empty() ? "" : "    where:\n" + where_lines) + "    " +
           header + ":\n" + reduce_lines + "    on tick:\n" + handler_lines;
}

std::string team_rule(const std::string& reduce_lines, const std::string& handler_lines,
                      const std::string& where_lines = "") {
    return reduce_rule("reduce", reduce_lines, handler_lines, where_lines);
}

std::string grouped_rule(const std::string& per, const std::string& reduce_lines, const std::string& handler_lines,
                         const std::string& where_lines = "") {
    return reduce_rule("reduce per " + per, reduce_lines, handler_lines, where_lines);
}

bool reads_trait(const HandlerContract& contract, const std::string& trait) {
    return std::ranges::any_of(contract.reads, [&](const SymbolId& id) { return id.local_name == trait; });
}

bool writes_trait(const HandlerContract& contract, const std::string& trait) {
    return std::ranges::any_of(contract.writes, [&](const SymbolId& id) { return id.local_name == trait; });
}

}  // namespace

// ── Reducer typing ──────────────────────────────────────────────────────────

TEST_CASE("Reduce: reducers have exact result types", "[semantic][rule-reduce]") {
    const auto analysis = analyze(grouped_rule("team", "        rows = count()\n"
                                                       "        players = count(player)\n"
                                                       "        points = sum(player[Member].points)\n"
                                                       "        speed = sum(player[Member].speed)\n"
                                                       "        low = min(player[Member].points, default = 0)\n"
                                                       "        fast = max(player[Member].speed, default = 0.0)\n"
                                                       "        ready = any(player[Member].ready)\n",
                                                       "        team[Team].total = rows + players + points + low\n"
                                                       "        team[Team].best = speed + fast\n"
                                                       "        team[Team].crowded = ready\n",
                                                       "        player[Member].team == team\n"));
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& reducers = analysis.rule("TeamScore").reduce->reducers;
    REQUIRE(reducers.size() == 7);
    CHECK(reducers[0].result_type.kind == TypeKind::Int);
    CHECK(reducers[1].result_type.kind == TypeKind::Int);
    CHECK(reducers[2].result_type.kind == TypeKind::Int);
    CHECK(reducers[3].result_type.kind == TypeKind::Float);
    CHECK(reducers[4].result_type.kind == TypeKind::Int);
    CHECK(reducers[5].result_type.kind == TypeKind::Float);
    CHECK(reducers[6].result_type.kind == TypeKind::Bool);
}

TEST_CASE("Reduce: aggregate types are checked in the handler", "[semantic][rule-reduce]") {
    const auto analysis = analyze(grouped_rule("team", "        ready = any(player[Member].ready)\n",
                                                       "        let total: int = ready\n"));
    CHECK_FALSE(analysis.clean());
}

TEST_CASE("Reduce: min and max need a default of the input type", "[semantic][rule-reduce]") {
    CHECK(analyze(grouped_rule("team", "        low = min(player[Member].points, default = 0.0)\n",
                                       "        let x = low\n"))
              .has("min(...) default must be of type 'int'"));
}

TEST_CASE("Reduce: a handler read of a default-free min or max needs a default", "[semantic][rule-reduce]") {
    const auto analysis = analyze(grouped_rule("team", "        fastest = max(player[Member].speed)\n",
                                               "        team[Team].best = fastest\n",
                                               "        player[Member].team == team\n"));
    CHECK(analysis.has("max(...) 'fastest' needs `default = <value>`: the handler on 'tick' reads it at line"));
    CHECK(analysis.has("where a group can have no rows"));
}

TEST_CASE("Reduce: a sort key read of a default-free min or max needs a default", "[semantic][rule-reduce]") {
    const auto analysis = analyze("rule TeamScore:\n" + kTeamPairs +
                                  "    reduce per team:\n"
                                  "        slowest = min(player[Member].points)\n"
                                  "        n = count()\n"
                                  "    order by:\n"
                                  "        slowest desc\n"
                                  "    on tick:\n"
                                  "        team[Team].total = n\n");
    CHECK(analysis.has("min(...) 'slowest' needs `default = <value>`: a sort key reads it at line"));
}

TEST_CASE("Reduce: a global min or max always needs a default", "[semantic][rule-reduce]") {
    CHECK(analyze(team_rule("        fastest = max(player[Member].speed)\n", "        let x = fastest\n"))
              .has("max(...) 'fastest' needs `default = <value>`: the handler on 'tick' reads it"));
}

TEST_CASE("Reduce: sum, min and max take int or float", "[semantic][rule-reduce]") {
    CHECK(analyze(grouped_rule("team", "        s = sum(player[Member].ready)\n",
                                       "        let x = 1\n"))
              .has("'int', 'float', 'duration', 'vec2', 'vec3' or 'color'"));
    CHECK(analyze(grouped_rule("team", "        s = min(player[Member].team, default = team)\n",
                                       "        let x = 1\n"))
              .has("'int', 'float' or 'duration'"));
}

TEST_CASE("Reduce: sum takes vec2 and vec3 and keeps the type", "[semantic][rule-reduce]") {
    const auto analysis = analyze(grouped_rule("team", "        push = sum(player[Member].push)\n"
                                                       "        drift = sum(player[Member].drift)\n",
                                                       "        team[Team].push = push\n"
                                                       "        team[Team].drift = drift\n"));
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& reducers = analysis.rule("TeamScore").reduce->reducers;
    REQUIRE(reducers.size() == 2);
    CHECK(reducers[0].result_type.kind == TypeKind::Vec3);
    CHECK(reducers[1].result_type.kind == TypeKind::Vec2);
}

TEST_CASE("Reduce: vector min and max are rejected with a location", "[semantic][rule-reduce]") {
    for (const std::string reducer : {"min", "max"}) {
        const auto analysis = analyze(grouped_rule("team", "        v = " + reducer + "(player[Member].push, default = vec3(0.0, 0.0, 0.0))\n",
                                                           "        let x = 1\n"));
        CHECK(analysis.has("'int', 'float' or 'duration'"));
        const auto error = std::ranges::find_if(
            analysis.diagnostics, [](const Diagnostic& d) { return d.level == DiagnosticLevel::Error; });
        REQUIRE(error != analysis.diagnostics.end());
        CHECK(error->location.line > 0);
    }
}

TEST_CASE("Reduce: product takes int, float and color and keeps the type", "[semantic][rule-reduce]") {
    const auto analysis = analyze(grouped_rule("team", "        points = product(player[Member].points)\n"
                                                       "        gain = product(player[Member].gain)\n"
                                                       "        tint = product(player[Member].tint)\n",
                                                       "        team[Team].total = points\n"
                                                       "        team[Team].gain = gain\n"
                                                       "        team[Team].tint = tint\n"));
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& reducers = analysis.rule("TeamScore").reduce->reducers;
    REQUIRE(reducers.size() == 3);
    CHECK(reducers[0].kind == ReducerKind::Product);
    CHECK(reducers[0].result_type.kind == TypeKind::Int);
    CHECK(reducers[1].result_type.kind == TypeKind::Float);
    CHECK(reducers[2].result_type.kind == TypeKind::Color);
}

TEST_CASE("Reduce: product rejects bool, vectors, duration and string", "[semantic][rule-reduce]") {
    for (const auto& [field, type] : std::initializer_list<std::pair<std::string, std::string>>{
             {"ready", "bool"}, {"drift", "vec2"}, {"push", "vec3"}, {"delay", "duration"}, {"label", "string"}}) {
        const auto analysis =
            analyze(grouped_rule("team", "        p = product(player[Member]." + field + ")\n", "        let x = p\n"));
        INFO(describe(analysis));
        CHECK(analysis.has("product(...) input must be of type 'int', 'float' or 'color', got '" + type + "'"));
    }
}

TEST_CASE("Reduce: product needs no default, and a given default has the input type", "[semantic][rule-reduce]") {
    const auto free_read = analyze(team_rule("        gain = product(player[Member].gain)\n", "        let x = gain\n"));
    INFO(describe(free_read));
    CHECK(free_read.clean());
    CHECK(analyze(team_rule("        gain = product(player[Member].gain, default = 2.0)\n", "        let x = gain\n"))
              .clean());
    CHECK(analyze(team_rule("        gain = product(player[Member].gain, default = 2)\n", "        let x = gain\n"))
              .has("product(...) default must be of type 'float', got 'int'"));
}

TEST_CASE("Reduce: an unread product is an error", "[semantic][rule-reduce]") {
    CHECK(analyze(team_rule("        gain = product(player[Member].gain)\n", "        let x = 1\n"))
              .has("reducer 'gain' is never read"));
}

TEST_CASE("Reduce: sum takes color and keeps the type", "[semantic][rule-reduce]") {
    const auto analysis = analyze(grouped_rule("team", "        flash = sum(player[Member].tint)\n",
                                                       "        team[Team].tint = flash\n"));
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    CHECK(analysis.rule("TeamScore").reduce->reducers[0].result_type.kind == TypeKind::Color);
}

TEST_CASE("Reduce: any takes a bool", "[semantic][rule-reduce]") {
    CHECK(analyze(grouped_rule("team", "        a = any(player[Member].points)\n",
                                       "        let x = 1\n"))
              .has("'bool'"));
}

TEST_CASE("Reduce: count of a name that is not a pair binding is rejected", "[semantic][rule-reduce]") {
    CHECK(analyze(grouped_rule("team", "        n = count(coach)\n",
                                       "        let x = 1\n"))
              .has("pair binding"));
    CHECK(analyze("rule Count:\n"
                  "    each:\n"
                  "        Enemy as e\n"
                  "    reduce:\n"
                  "        n = count(e)\n"
                  "    on tick:\n"
                  "        Board[Stats].enemies = n\n")
              .has("pair binding"));
}

TEST_CASE("Reduce: reducer inputs must be pure", "[semantic][rule-reduce]") {
    CHECK(analyze(grouped_rule("team", "        n = sum(query.hierarchy_preorder[Enemy]())\n",
                                       "        let x = 1\n"))
              .has("pure"));
}

TEST_CASE("Reduce: reducer inputs resolve function calls", "[semantic][rule-reduce]") {
    const auto analysis = analyze("func doubled(value: int) int:\n"
                                  "    return value * 2\n" +
                                  grouped_rule("team", "        total = sum(doubled(player[Member].points))\n",
                                                       "        team[Team].total = total\n"));
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& input = *analysis.rule("TeamScore").reduce->reducers.front().input;
    const auto* call  = std::get_if<CallExpr>(&input.expr);
    REQUIRE(call != nullptr);
    REQUIRE(call->resolved_callee_id.has_value());
    CHECK(call->resolved_callee_id->local_name == "doubled");
}

TEST_CASE("Reduce: reducer names are unique and don't shadow bindings", "[semantic][rule-reduce]") {
    CHECK(analyze(grouped_rule("team", "        n = count()\n"
                                       "        n = count(player)\n",
                                       "        let x = 1\n"))
              .has("duplicate"));
    CHECK(analyze(grouped_rule("team", "        player = count()\n",
                                       "        let x = 1\n"))
              .has("player"));
}

TEST_CASE("Reduce: aggregates are immutable", "[semantic][rule-reduce]") {
    CHECK_FALSE(analyze(grouped_rule("team", "        n = count()\n",
                                             "        n = 3\n"))
                    .clean());
}

// ── Domains ─────────────────────────────────────────────────────────────────

TEST_CASE("Reduce: a selectionless rule rejects reduce", "[semantic][rule-reduce]") {
    CHECK(analyze("rule Nothing:\n"
                  "    reduce:\n"
                  "        n = count()\n"
                  "    on tick:\n"
                  "        Board[Stats].enemies = n\n")
              .has("`reduce:` requires an `each:` or `pairs:` clause"));
}

TEST_CASE("Reduce: a global reduce over a filter domain is accepted", "[semantic][rule-reduce]") {
    const auto analysis = analyze("rule Count:\n"
                                  "    each:\n"
                                  "        Enemy as e\n"
                                  "    reduce:\n"
                                  "        n = count()\n"
                                  "        threat = sum(e.threat)\n"
                                  "    on tick:\n"
                                  "        Board[Stats].enemies = n + threat\n");
    INFO(describe(analysis));
    CHECK(analysis.clean());
}

TEST_CASE("Reduce: per needs a declared pair binding", "[semantic][rule-reduce]") {
    CHECK(analyze("rule Count:\n"
                  "    each:\n"
                  "        Enemy as e\n"
                  "    reduce per e:\n"
                  "        n = count()\n"
                  "    on tick:\n"
                  "        let x = n\n")
              .has("`per` requires a `pairs:` clause"));
    CHECK(analyze(grouped_rule("coach", "        n = count()\n",
                                        "        let x = n\n"))
              .has("pair binding"));
}

TEST_CASE("Reduce: lifecycle triggers are rejected on a reduced rule", "[semantic][rule-reduce]") {
    CHECK_FALSE(analyze("rule Count:\n"
                        "    each:\n"
                        "        Enemy as e\n"
                        "    reduce:\n"
                        "        n = count()\n"
                        "    on added Enemy:\n"
                        "        Board[Stats].enemies = n\n")
                    .clean());
}

// ── Scope after reduction ───────────────────────────────────────────────────

TEST_CASE("Reduce: the eliminated binding is not accessible", "[semantic][rule-reduce]") {
    CHECK_FALSE(analyze(grouped_rule("team", "        n = count()\n",
                                             "        let p = player[Member].points\n"))
                    .clean());
    CHECK_FALSE(analyze(grouped_rule("team", "        n = count()\n",
                                             "        emit Ping to player\n"))
                    .clean());
}

TEST_CASE("Reduce: a global reduce eliminates every binding", "[semantic][rule-reduce]") {
    CHECK_FALSE(analyze(team_rule("        n = count()\n", "        let p = team[Team].id\n")).clean());
    CHECK_FALSE(analyze("rule Count:\n"
                        "    each:\n"
                        "        Enemy as e\n"
                        "    reduce:\n"
                        "        n = count()\n"
                        "    on tick:\n"
                        "        Board[Stats].enemies = e.threat\n")
                    .clean());
}

TEST_CASE("Reduce: the retained binding is writable", "[semantic][rule-reduce]") {
    const auto analysis = analyze(grouped_rule("team", "        total = sum(player[Member].points)\n",
                                                       "        team[Team].total = total\n",
                                                       "        player[Member].team == team\n"));
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& contract = analysis.contract("TeamScore");
    CHECK(writes_trait(contract, "Team"));
    CHECK(reads_trait(contract, "Member"));
    REQUIRE(contract.reduction.has_value());
    REQUIRE(contract.reduction->group_binding.has_value());
    CHECK(*contract.reduction->group_binding == 0);
}

TEST_CASE("Reduce: reducer reads join the handler contract", "[semantic][rule-reduce]") {
    const auto analysis = analyze("rule Count:\n"
                                  "    each:\n"
                                  "        Enemy as e\n"
                                  "    reduce:\n"
                                  "        threat = sum(e.threat)\n"
                                  "    on tick:\n"
                                  "        Board[Stats].enemies = threat\n");
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& contract = analysis.contract("Count");
    CHECK(reads_trait(contract, "Enemy"));
    CHECK_FALSE(writes_trait(contract, "Enemy"));
    REQUIRE(contract.reduction.has_value());
    CHECK_FALSE(contract.reduction->group_binding.has_value());
}

// ── order by / limit after reduce ───────────────────────────────────────────

TEST_CASE("Reduce: sort keys read aggregates and the retained binding", "[semantic][rule-reduce]") {
    const auto analysis = analyze("rule Rank:\n" + kTeamPairs +
                                  "    reduce per team:\n"
                                  "        total = sum(player[Member].points)\n"
                                  "    order by:\n"
                                  "        total desc\n"
                                  "        team[Team].id\n"
                                  "    limit: 2\n"
                                  "    on tick:\n"
                                  "        team[Team].crowded = true\n");
    INFO(describe(analysis));
    CHECK(analysis.clean());
}

TEST_CASE("Reduce: sort keys can't read the eliminated binding", "[semantic][rule-reduce]") {
    CHECK_FALSE(analyze("rule Rank:\n" + kTeamPairs +
                        "    reduce per team:\n"
                        "        total = sum(player[Member].points)\n"
                        "    order by:\n"
                        "        player[Member].points\n"
                        "    on tick:\n"
                        "        let x = total\n")
                    .clean());
}

TEST_CASE("Reduce: a per-binding limit is rejected", "[semantic][rule-reduce]") {
    CHECK(analyze("rule Rank:\n" + kTeamPairs +
                  "    reduce per team:\n"
                  "        total = sum(player[Member].points)\n"
                  "    limit: 1 per team\n"
                  "    on tick:\n"
                  "        let x = total\n")
              .has("`limit: ... per` cannot be combined with `reduce:`"));
}

// ── where: split ────────────────────────────────────────────────────────────

TEST_CASE("Reduce: a where predicate reading only the per binding filters groups", "[semantic][rule-reduce]") {
    const auto analysis = analyze(grouped_rule("team", "        n = count()\n",
                                                       "        team[Team].total = n\n",
                                                       "        team[Team].active\n"
                                                       "        player[Member].team == team\n"
                                                       "        player[Member].points > 0\n"));
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& reduce = *analysis.rule("TeamScore").reduce;
    CHECK(reduce.group_predicates == std::vector<std::size_t>{0});
}

TEST_CASE("Reduce: without per every where predicate filters rows", "[semantic][rule-reduce]") {
    const auto analysis = analyze(team_rule("        n = count()\n",
                                            "        Board[Stats].enemies = n\n",
                                            "        team[Team].active\n"
                                            "        player[Member].team == team\n"));
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    CHECK(analysis.rule("TeamScore").reduce->group_predicates.empty());
}
TEST_CASE("Reduce: a var local is reassignable in pair handlers", "[semantic][rule-reduce][pair-relations]") {
    const auto analysis = analyze("rule Plain:\n" + kTeamPairs +
                                  "    on tick:\n"
                                  "        var n = 0\n"
                                  "        n = 1\n" +
                                  grouped_rule("team", "        total = sum(player[Member].points)\n",
                                                       "        var best = total\n"
                                                       "        best = best + 1\n"
                                                       "        team[Team].total = best\n"));
    INFO(describe(analysis));
    CHECK(analysis.clean());
    CHECK_FALSE(analyze("rule Plain:\n" + kTeamPairs +
                        "    on tick:\n"
                        "        let n = 0\n"
                        "        n = 1\n")
                    .clean());
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity,bugprone-unchecked-optional-access)
