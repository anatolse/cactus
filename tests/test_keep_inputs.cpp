// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "common/error_reporter.hpp"
#include "frontend/keep_inputs.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/semantic_analyzer.hpp"
#include "linked_program.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <optional>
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
    "group keeps:\n"
    "    phase: fixed_tick\n"
    "trait Unit:\n"
    "    let id: int = 0\n"
    "    var x: int = 0\n"
    "    var y: int = 0\n"
    "trait Frozen\n"
    "trait Marked\n"
    "trait Seen\n"
    "trait Stats:\n"
    "    var limit: int = 0\n"
    "relation Link:\n"
    "    from: Unit\n"
    "    to: Unit\n"
    "relation Reach = closure(Link)\n"
    "relation Kept:\n"
    "    from: Unit\n"
    "    to: Unit\n"
    "relation Echo:\n"
    "    from: Unit\n"
    "    to: Unit\n"
    "relation After:\n"
    "    from: Unit\n"
    "    to: Unit\n"
    "entity Board:\n"
    "    Stats\n"
    "entity Root:\n"
    "    Unit\n";

struct Analysis {
    std::unique_ptr<ProgramNode> ast;
    DecoratedProgram program;
    std::vector<Diagnostic> diagnostics;

    [[nodiscard]] KeepInputs inputs(const std::string& rule) const {
        const auto found = std::ranges::find_if(program.handler_contracts,
                                                [&](const auto& contract) { return contract.rule.local_name == rule; });
        REQUIRE(found != program.handler_contracts.end());
        const auto trait = [&](const SymbolId& symbol) -> const ResolvedTrait* {
            const auto it = program.traits.find(symbol.local_name);
            return it == program.traits.end() ? nullptr : &it->second;
        };
        const auto relation = [&](const SymbolId& symbol) -> const ResolvedRelation* {
            const auto it = program.relations.find(symbol.local_name);
            return it == program.relations.end() ? nullptr : &it->second;
        };
        return keep_inputs(*found, trait, relation);
    }

    [[nodiscard]] KeepEvaluation evaluation(const std::string& rule) const {
        const auto contract = std::ranges::find_if(
            program.handler_contracts, [&](const auto& candidate) { return candidate.rule.local_name == rule; });
        REQUIRE(contract != program.handler_contracts.end());
        const RuleNode* node = nullptr;
        for (const auto& decl : ast->declarations) {
            if (const auto* candidate = std::get_if<RuleNode>(&decl); candidate != nullptr && candidate->name == rule) {
                node = candidate;
            }
        }
        REQUIRE(node != nullptr);
        const auto relation = [&](const SymbolId& symbol) -> const ResolvedRelation* {
            const auto it = program.relations.find(symbol.local_name);
            return it == program.relations.end() ? nullptr : &it->second;
        };
        return classify_keep(*node, *contract, relation);
    }

    // The bound ends of each relation the keep's tests read, as "Relation:from,to" with 0/1 flags.
    [[nodiscard]] std::vector<std::string> keep_ends(const std::string& rule) const {
        const auto contract = std::ranges::find_if(
            program.handler_contracts, [&](const auto& candidate) { return candidate.rule.local_name == rule; });
        REQUIRE(contract != program.handler_contracts.end());
        const auto node = std::ranges::find_if(ast->declarations, [&](const auto& decl) {
            const auto* candidate = std::get_if<RuleNode>(&decl);
            return candidate != nullptr && candidate->name == rule;
        });
        REQUIRE(node != ast->declarations.end());
        const auto relation = [&](const SymbolId& symbol) -> const ResolvedRelation* {
            const auto it = program.relations.find(symbol.local_name);
            return it == program.relations.end() ? nullptr : &it->second;
        };
        std::vector<std::string> result;
        for (const auto& ends : keep_relation_ends(std::get<RuleNode>(*node), *contract, relation)) {
            result.push_back(ends.relation.local_name + ":" + (ends.from ? "1" : "0") + "," + (ends.to ? "1" : "0"));
        }
        return result;
    }

    // The keep's relation join plan, as "links ; tests": one link per `or` branch, then each bound test.
    [[nodiscard]] std::string join(const std::string& rule) const {
        const auto contract = std::ranges::find_if(
            program.handler_contracts, [&](const auto& candidate) { return candidate.rule.local_name == rule; });
        REQUIRE(contract != program.handler_contracts.end());
        const auto node = std::ranges::find_if(ast->declarations, [&](const auto& decl) {
            const auto* candidate = std::get_if<RuleNode>(&decl);
            return candidate != nullptr && candidate->name == rule;
        });
        REQUIRE(node != ast->declarations.end());
        const auto relation = [&](const SymbolId& symbol) -> const ResolvedRelation* {
            const auto it = program.relations.find(symbol.local_name);
            return it == program.relations.end() ? nullptr : &it->second;
        };
        const auto plan = keep_join_plan(std::get<RuleNode>(*node), *contract, relation);
        if (!plan.has_value()) {
            return "none";
        }
        const auto end = [](const std::optional<KeepElementEnd>& at) {
            if (!at.has_value()) {
                return std::string("_");
            }
            const auto suffix = !at->end.has_value()                  ? ""
                                : *at->end == RelationEndpoint::From ? ".from"
                                                                     : ".to";
            return std::to_string(at->binding) + suffix;
        };
        std::string text;
        for (const auto& link : plan->branches) {
            text += text.empty() ? "" : " | ";
            text += link.relation.has_value()
                        ? link.relation->local_name + "(" + end(link.from) + "," + end(link.to) + ")"
                        : end(link.from) + "==" + end(link.to);
        }
        text += " ;";
        for (const auto& test : plan->tests) {
            text += " " + test.relation.local_name + "(" + end(test.from) + "," + end(test.to) + ")";
        }
        return text;
    }

    [[nodiscard]] std::optional<HandlerEvaluation> phase_level(const std::string& rule) const {
        const auto contract = std::ranges::find_if(
            program.handler_contracts, [&](const auto& candidate) { return candidate.rule.local_name == rule; });
        REQUIRE(contract != program.handler_contracts.end());
        const RuleNode* node = nullptr;
        for (const auto& decl : ast->declarations) {
            if (const auto* candidate = std::get_if<RuleNode>(&decl); candidate != nullptr && candidate->name == rule) {
                node = candidate;
            }
        }
        REQUIRE(node != nullptr);
        const auto* handler = rule_handler(*node, contract->trigger);
        REQUIRE(handler != nullptr);
        const auto relation = [&](const SymbolId& symbol) -> const ResolvedRelation* {
            const auto it = program.relations.find(symbol.local_name);
            return it == program.relations.end() ? nullptr : &it->second;
        };
        const auto func = [&](const SymbolId& symbol) -> const ResolvedFunc* {
            for (const auto& [_, candidate] : program.funcs) {
                if (candidate.name == symbol.local_name) {
                    return &candidate;
                }
            }
            return nullptr;
        };
        return classify_phase_handler(
            *node,
            *handler,
            *contract,
            {.find_relation = relation, .find_func = func, .external_writers = external_writers(program.execution_graph)});
    }
};

Analysis analyze(const std::string& body) {
    Analysis analysis;
    ErrorReporter errors;
    Lexer lexer("module game\n" + kPrelude + body, "game.cactus", errors);
    Parser parser(lexer.tokenize(), errors);
    analysis.ast = std::make_unique<ProgramNode>(parser.parse_program());
    REQUIRE_FALSE(errors.has_errors());
    SemanticAnalyzer analyzer(errors);
    analysis.program     = analyzer.analyze(*analysis.ast, cactus_test::leaf_module_imports("std.input", "std.input"));
    analysis.diagnostics = errors.diagnostics();
    for (const auto& diagnostic : analysis.diagnostics) {
        INFO(diagnostic.message);
        CHECK(diagnostic.level != DiagnosticLevel::Error);
    }
    return analysis;
}

std::vector<std::string> names(const std::vector<SymbolId>& symbols) {
    std::vector<std::string> result;
    result.reserve(symbols.size());
    for (const auto& symbol : symbols) {
        result.push_back(symbol.local_name);
    }
    return result;
}

std::vector<std::string> names(const std::vector<TraitFieldRef>& fields) {
    std::vector<std::string> result;
    result.reserve(fields.size());
    for (const auto& field : fields) {
        result.push_back(field.trait.local_name + "." + field.field.value_or("*"));
    }
    return result;
}

}  // namespace

TEST_CASE("keep inputs: a unary keep reads its domain and only its var fields", "[keep-inputs]") {
    const auto analysis = analyze(
        "rule Odd:\n"
        "    each: Unit as u\n"
        "    without:\n"
        "        Frozen\n"
        "    group: keeps\n"
        "    where:\n"
        "        u.x % 2 == 1 and u.id > 0\n"
        "    keep Marked\n");
    const auto inputs = analysis.inputs("Odd");
    CHECK(names(inputs.traits) == std::vector<std::string>{"Frozen", "Unit"});
    CHECK(names(inputs.fields) == std::vector<std::string>{"Unit.x"});
    CHECK(inputs.relations.empty());
}

TEST_CASE("keep inputs: a keep over let fields has no field inputs", "[keep-inputs]") {
    const auto analysis = analyze(
        "rule Pairs:\n"
        "    pairs:\n"
        "        a: Unit\n"
        "        b: Unit\n"
        "    group: keeps\n"
        "    where:\n"
        "        b[Unit].id == a[Unit].id + 1\n"
        "    keep Kept(a, b)\n");
    const auto inputs = analysis.inputs("Pairs");
    CHECK(names(inputs.traits) == std::vector<std::string>{"Unit"});
    CHECK(inputs.fields.empty());
}

TEST_CASE("keep inputs: named reads are inputs", "[keep-inputs]") {
    const auto analysis = analyze(
        "rule Limited:\n"
        "    each: Unit as u\n"
        "    group: keeps\n"
        "    where:\n"
        "        u.y < Board[Stats].limit\n"
        "    keep Marked\n");
    const auto inputs = analysis.inputs("Limited");
    CHECK(names(inputs.traits) == std::vector<std::string>{"Stats", "Unit"});
    CHECK(names(inputs.fields) == std::vector<std::string>{"Stats.limit", "Unit.y"});
    CHECK(inputs.relations.empty());
}

TEST_CASE("keep inputs: a relation test reads the relation", "[keep-inputs]") {
    const auto analysis = analyze(
        "rule Linked:\n"
        "    each: Unit as u\n"
        "    group: keeps\n"
        "    where:\n"
        "        Link(u, _)\n"
        "    keep Marked\n");
    const auto inputs = analysis.inputs("Linked");
    CHECK(names(inputs.relations) == std::vector<std::string>{"Link"});
}

TEST_CASE("keep inputs: a derived relation is replaced by its source and members", "[keep-inputs]") {
    const auto analysis = analyze(
        "rule Reached:\n"
        "    each: Reach as r\n"
        "    group: keeps\n"
        "    where: r.from == Root\n"
        "    keep Kept(r.from, r.to)\n");
    const auto inputs = analysis.inputs("Reached");
    CHECK(names(inputs.traits) == std::vector<std::string>{"Unit"});
    CHECK(names(inputs.relations) == std::vector<std::string>{"Link"});
}

std::string full_reason(const Analysis& analysis, const std::string& rule) {
    const auto evaluation = analysis.evaluation(rule);
    CHECK(evaluation.level == KeepLevel::Full);
    return evaluation.reason;
}

TEST_CASE("keep levels: own-binding unary and equality pair keeps are delta", "[keep-levels]") {
    const auto analysis = analyze(
        "rule Odd:\n"
        "    each: Unit as u\n"
        "    group: keeps\n"
        "    where:\n"
        "        u.x % 2 == 1\n"
        "    keep Marked\n"
        "    when:\n"
        "        Board[Stats].limit > 0\n"
        "rule Pairs:\n"
        "    pairs:\n"
        "        a: Unit\n"
        "        b: Unit\n"
        "    group: keeps\n"
        "    where:\n"
        "        b[Unit].id == a[Unit].id + 1\n"
        "    keep Kept(a, b)\n");
    CHECK(analysis.evaluation("Odd").level == KeepLevel::Delta);
    CHECK(analysis.evaluation("Pairs").level == KeepLevel::Delta);
}

TEST_CASE("keep levels: each construct that reads beyond the row is named", "[keep-levels]") {
    const auto analysis = analyze(
        "rule Limited:\n"
        "    each: Unit as u\n"
        "    group: keeps\n"
        "    where:\n"
        "        u.y < Board[Stats].limit\n"
        "    keep Marked\n"
        "rule Linked:\n"
        "    each: Unit as u\n"
        "    group: keeps\n"
        "    where:\n"
        "        Link(u, _)\n"
        "    keep Frozen\n"
        "rule Reached:\n"
        "    each: Unit as u\n"
        "    group: keeps\n"
        "    where:\n"
        "        Reach(Root, u)\n"
        "    keep Seen\n");
    CHECK(full_reason(analysis, "Limited") == "the named entity read `Board[Stats]`");
    CHECK(full_reason(analysis, "Linked") == "the relation test `Link`");
    CHECK(full_reason(analysis, "Reached") == "the derived relation `Reach`");
}

TEST_CASE("keep levels: a relation test with an end bound to the row is delta", "[keep-levels]") {
    const auto analysis = analyze(
        "rule Linked:\n"
        "    each: Unit\n"
        "    group: keeps\n"
        "    where:\n"
        "        Link(self, _)\n"
        "    keep Frozen\n"
        "rule Targeted:\n"
        "    each: Unit\n"
        "    group: keeps\n"
        "    where:\n"
        "        Link(_, self) or Echo(Root, self)\n"
        "    keep Marked\n");
    CHECK(analysis.evaluation("Linked").level == KeepLevel::Delta);
    CHECK(analysis.keep_ends("Linked") == std::vector<std::string>{"Link:1,0"});
    CHECK(analysis.evaluation("Targeted").level == KeepLevel::Delta);
    CHECK(analysis.keep_ends("Targeted") == std::vector<std::string>{"Echo:0,1", "Link:0,1"});
}

TEST_CASE("keep levels: a pair keep binds both ends; an unbound test is full", "[keep-levels]") {
    const auto analysis = analyze(
        "rule Both:\n"
        "    pairs:\n"
        "        a: Unit\n"
        "        b: Unit\n"
        "    group: keeps\n"
        "    where:\n"
        "        a[Unit].id == b[Unit].id\n"
        "        Link(a, b)\n"
        "        Echo(b, _)\n"
        "    keep Kept(a, b)\n"
        "rule Rooted:\n"
        "    each: Unit\n"
        "    group: keeps\n"
        "    where:\n"
        "        Link(Root, _)\n"
        "    keep Seen\n");
    CHECK(analysis.evaluation("Both").level == KeepLevel::Delta);
    CHECK(analysis.keep_ends("Both") == std::vector<std::string>{"Echo:1,0", "Link:1,1"});
    CHECK(full_reason(analysis, "Rooted") == "the relation test `Link`");
    CHECK(analysis.keep_ends("Rooted").empty());
}

TEST_CASE("keep levels: a keep reads its own cells at the delta level and a single trait's at full",
          "[keep-levels][trait-dimensions]") {
    const auto analysis = analyze(
        "trait Stock:\n"
        "    dim slot: int in range(0, 3)\n"
        "    var count: int = 0\n"
        "single trait Gas:\n"
        "    dim x: int in range(0, 4)\n"
        "    var density: float = 0.0\n"
        "entity Store:\n"
        "    Stock\n"
        "entity Cloud:\n"
        "    Gas\n"
        "rule Stocked:\n"
        "    each: Stock\n"
        "    group: keeps\n"
        "    where:\n"
        "        self[Stock][1].count > 0\n"
        "    keep Marked\n"
        "rule Gassy:\n"
        "    each: Unit as u\n"
        "    group: keeps\n"
        "    where:\n"
        "        Gas[u.x].density > 0.3\n"
        "    keep Seen\n");
    CHECK(analysis.evaluation("Stocked").level == KeepLevel::Delta);
    CHECK(names(analysis.inputs("Stocked").fields) == std::vector<std::string>{"Stock.count"});
    CHECK(full_reason(analysis, "Gassy") == "the single trait read `Gas[...]`");
    CHECK(names(analysis.inputs("Gassy").fields) == std::vector<std::string>{"Gas.density", "Unit.x"});
}

TEST_CASE("keep levels: indexing a selected trait or its alias reads the keep's own cells",
          "[keep-levels][trait-dimensions]") {
    const auto analysis = analyze(
        "trait Stock:\n"
        "    dim slot: int in range(0, 3)\n"
        "    var count: int = 0\n"
        "single trait Gas:\n"
        "    dim x: int in range(0, 4)\n"
        "    var density: float = 0.0\n"
        "entity Store:\n"
        "    Stock\n"
        "entity Cloud:\n"
        "    Gas\n"
        "rule ByName:\n"
        "    each: Stock\n"
        "    group: keeps\n"
        "    where:\n"
        "        Stock[1].count > 0\n"
        "    keep Marked\n"
        "rule ByAlias:\n"
        "    each: Stock as stock\n"
        "    group: keeps\n"
        "    where:\n"
        "        stock[1].count > 0\n"
        "    keep Seen\n"
        "rule SelectedSingle:\n"
        "    each: Gas\n"
        "    group: keeps\n"
        "    where:\n"
        "        Gas[2].density > 0.3\n"
        "    keep Frozen\n");
    for (const std::string rule : {"ByName", "ByAlias"}) {
        CAPTURE(rule);
        CHECK(analysis.evaluation(rule).level == KeepLevel::Delta);
        CHECK(names(analysis.inputs(rule).fields) == std::vector<std::string>{"Stock.count"});
    }
    CHECK(analysis.evaluation("SelectedSingle").level == KeepLevel::Delta);
}

TEST_CASE("keep levels: a row domain over a stored relation is delta", "[keep-levels]") {
    const auto analysis = analyze(
        "rule Rows:\n"
        "    each: Link as l\n"
        "    group: keeps\n"
        "    keep Kept(l.to, l.from)\n");
    CHECK(analysis.evaluation("Rows").level == KeepLevel::Delta);
}

TEST_CASE("keep levels: a read through a relation end is named", "[keep-levels]") {
    const auto analysis = analyze(
        "rule Ahead:\n"
        "    each: Link as l\n"
        "    group: keeps\n"
        "    where:\n"
        "        l.to[Unit].x > l.from[Unit].x\n"
        "    keep Kept(l.to, l.from)\n");
    CHECK(full_reason(analysis, "Ahead") == "the read through relation end `l.to`");
    CHECK(names(analysis.inputs("Ahead").traits) == std::vector<std::string>{"Unit"});
}

TEST_CASE("keep levels: derived row domains, row bindings and products are full", "[keep-levels]") {
    const auto analysis = analyze(
        "rule Rows:\n"
        "    each: Reach as r\n"
        "    group: keeps\n"
        "    where: r.from == Root\n"
        "    keep Kept(r.from, r.to)\n"
        "rule Mixed:\n"
        "    pairs:\n"
        "        u: Unit\n"
        "        l: Link\n"
        "    group: keeps\n"
        "    where: l.from == u\n"
        "    keep Echo(u, l.to)\n"
        "rule Behind:\n"
        "    pairs:\n"
        "        a: Unit\n"
        "        b: Unit\n"
        "    group: keeps\n"
        "    where:\n"
        "        b[Unit].x < a[Unit].x\n"
        "    keep After(a, b)\n");
    CHECK(full_reason(analysis, "Rows") == "the row domain over the derived relation `Reach`");
    CHECK(analysis.evaluation("Mixed").level == KeepLevel::Delta);
    CHECK(full_reason(analysis, "Behind") == "the pair plan, which can't look up rows from both bindings");
}

TEST_CASE("keep levels: a relation test that links a pair's entities is a join", "[keep-levels][relation-joins]") {
    const auto analysis = analyze(
        "relation Out1:\n"
        "    from: Unit\n"
        "    to: Unit\n"
        "relation Out2:\n"
        "    from: Unit\n"
        "    to: Unit\n"
        "relation Out3:\n"
        "    from: Unit\n"
        "    to: Unit\n"
        "rule Linked:\n"
        "    pairs:\n"
        "        a: Unit\n"
        "        b: Unit\n"
        "    group: keeps\n"
        "    where: Link(a, b)\n"
        "    reduce per a:\n"
        "        total = count()\n"
        "    keep Marked on a if total > 0\n"
        "rule Either:\n"
        "    pairs:\n"
        "        a: Unit\n"
        "        b: Unit\n"
        "    group: keeps\n"
        "    where:\n"
        "        (Echo(a, b) and b[Unit].x == 1) or (After(b, a) and b[Unit].y == 0)\n"
        "    keep Out1(a, b)\n"
        "rule Loose:\n"
        "    pairs:\n"
        "        a: Unit\n"
        "        b: Unit\n"
        "    group: keeps\n"
        "    where:\n"
        "        Echo(a, b) or b[Unit].x > a[Unit].x\n"
        "    keep Out2(a, b)\n"
        "rule Closed:\n"
        "    pairs:\n"
        "        a: Unit\n"
        "        b: Unit\n"
        "    group: keeps\n"
        "    where: Reach(a, b)\n"
        "    keep Out3(a, b)\n");
    CHECK(analysis.evaluation("Linked").level == KeepLevel::Delta);
    CHECK(analysis.join("Linked") == "Link(0,1) ; Link(0,1)");
    CHECK(analysis.evaluation("Either").level == KeepLevel::Delta);
    CHECK(analysis.join("Either") == "Echo(0,1) | After(1,0) ; After(1,0) Echo(0,1)");
    CHECK(full_reason(analysis, "Loose") == "the pair plan, which can't look up rows from both bindings");
    CHECK(analysis.join("Loose") == "none");
    CHECK(full_reason(analysis, "Closed") == "the derived relation `Reach`");
    CHECK(analysis.join("Closed") == "none");
}

TEST_CASE("keep levels: relation rows bind a keep through their ends", "[keep-levels][relation-joins]") {
    const auto analysis = analyze(
        "relation Out1:\n"
        "    from: Unit\n"
        "    to: Unit\n"
        "relation Out2:\n"
        "    from: Unit\n"
        "    to: Unit\n"
        "relation Out3:\n"
        "    from: Unit\n"
        "    to: Unit\n"
        "rule Front:\n"
        "    pairs:\n"
        "        owner: Link\n"
        "        step: Echo\n"
        "    group: keeps\n"
        "    where:\n"
        "        owner.from == step.from\n"
        "        not Link(step.to, _)\n"
        "    keep Out1(owner.to, step.to)\n"
        "rule Approach:\n"
        "    pairs:\n"
        "        a: Unit\n"
        "        step: Echo\n"
        "    group: keeps\n"
        "    where:\n"
        "        step.from == a\n"
        "        Link(a, step.to) or Kept(_, step.to)\n"
        "    keep Out2(a, step.to)\n"
        "rule Back:\n"
        "    pairs:\n"
        "        a: Unit\n"
        "        step: Echo\n"
        "    group: keeps\n"
        "    where: Link(step.to, a)\n"
        "    keep Out3(a, step.from)\n");
    CHECK(analysis.evaluation("Front").level == KeepLevel::Delta);
    CHECK(analysis.join("Front") == "0.from==1.from ; Link(1.to,_)");
    CHECK(analysis.keep_ends("Front") == std::vector<std::string>{"Link:1,0"});
    CHECK(analysis.evaluation("Approach").level == KeepLevel::Delta);
    CHECK(analysis.join("Approach") == "1.from==0 ; Kept(_,1.to) Link(0,1.to)");
    CHECK(analysis.keep_ends("Approach") == std::vector<std::string>{"Kept:0,1", "Link:1,1"});
    CHECK(analysis.evaluation("Back").level == KeepLevel::Delta);
    CHECK(analysis.join("Back") == "Link(1.to,0) ; Link(1.to,0)");
}

TEST_CASE("keep levels: an equality join of entities keeps its own plan", "[keep-levels][relation-joins]") {
    const auto analysis = analyze(
        "rule Pairs:\n"
        "    pairs:\n"
        "        a: Unit\n"
        "        b: Unit\n"
        "    group: keeps\n"
        "    where:\n"
        "        b[Unit].id == a[Unit].id + 1\n"
        "        Link(a, b)\n"
        "    keep Kept(a, b)\n");
    CHECK(analysis.evaluation("Pairs").level == KeepLevel::Delta);
    CHECK(analysis.join("Pairs") == "none");
}

// ── Phase handler levels ────────────────────────────────────────────────────

namespace {

const std::string kHandlerTraits =
    "trait Look:\n"
    "    var shade: int = 0\n"
    "    var glow: float = 0.0\n"
    "    var visible: bool = true\n"
    "trait Shadow:\n"
    "    let id: int = 0\n"
    "    var shade: int = 0\n"
    "event Ping\n"
    "extern func roll() int\n"
    "input Fire: button\n"
    "template Blank:\n"
    "    Seen\n";

// The evaluation of rule `R` in a program with `rule` as its only rule.
std::optional<HandlerEvaluation> phase_level_of(const std::string& rule) {
    return analyze(kHandlerTraits + rule).phase_level("R");
}

std::string handler_reason(const std::string& rule, HandlerLevel level) {
    const auto evaluation = phase_level_of(rule);
    REQUIRE(evaluation.has_value());
    CHECK(evaluation->level == level);
    return evaluation->reason;
}

// A unary fixed_tick rule over units whose body is `body`.
std::string unary_rule(const std::string& body) {
    return "rule R:\n"
           "    each: Unit as u, Look as l\n"
           "    on fixed_tick:\n" +
           body;
}

}  // namespace

TEST_CASE("phase handler levels: own-row field writes are delta", "[phase-handler-levels]") {
    const auto paint = phase_level_of(unary_rule("        l.shade = u.x * 2\n"));
    REQUIRE(paint.has_value());
    CHECK(paint->level == HandlerLevel::Delta);
    CHECK_FALSE(paint->written_binding.has_value());
    const auto copy = phase_level_of(
        "rule R:\n"
        "    pairs:\n"
        "        a: Unit\n"
        "        b: Shadow\n"
        "    where:\n"
        "        b[Shadow].id == a[Unit].id\n"
        "    limit: 1 per b\n"
        "    on fixed_tick:\n"
        "        b[Shadow].shade = a[Unit].x\n");
    REQUIRE(copy.has_value());
    CHECK(copy->level == HandlerLevel::Delta);
    CHECK(copy->written_binding == std::optional<std::size_t>{1});
}

TEST_CASE("phase handler levels: a join write of an own-row field is delta", "[phase-handler-levels]") {
    for (const auto* body : {"        l.visible = false\n", "        l.visible = u.x > 3 and l.visible\n",
                             "        l.visible = l.visible or u.x > 3\n"}) {
        CAPTURE(body);
        const auto level = phase_level_of(unary_rule(body));
        REQUIRE(level.has_value());
        CHECK(level->level == HandlerLevel::Delta);
    }
    CHECK(handler_reason(unary_rule("        l.shade += u.x\n"), HandlerLevel::EveryActivation) ==
          "the compound assignment to `Look.shade`");
}

TEST_CASE("phase handler levels: overwrites mixed with bool literals are delta", "[phase-handler-levels]") {
    for (const auto* body : {"        if u.x > 3:\n            l.visible = true\n        else:\n            l.visible = u.x > 1\n",
                             "        if u.x > 3:\n            l.visible = true\n        else:\n            l.visible = false\n"}) {
        CAPTURE(body);
        const auto level = phase_level_of(unary_rule(body));
        REQUIRE(level.has_value());
        CHECK(level->level == HandlerLevel::Delta);
    }
    CHECK(handler_reason(unary_rule("        if u.x > 3:\n            l.visible = u.x > 5\n        else:\n"
                                    "            l.visible = l.visible or u.x > 1\n"),
                         HandlerLevel::EveryActivation) == "the read of written field `Look.visible`");
}

TEST_CASE("phase handler levels: only field-assigning phase handlers are classified", "[phase-handler-levels]") {
    CHECK_FALSE(phase_level_of(unary_rule("        let x = u.x\n")).has_value());
    CHECK_FALSE(phase_level_of("rule R:\n"
                               "    each: Unit as u\n"
                               "    on Ping:\n"
                               "        u.y = u.x\n"
                               "rule Pinger:\n"
                               "    on fixed_tick:\n"
                               "        emit Ping\n")
                    .has_value());
}

TEST_CASE("phase handler levels: each construct that runs a handler every activation is named",
          "[phase-handler-levels]") {
    const std::vector<std::pair<std::string, std::string>> cases{
        {"        u.y = u.x\n        emit Ping to u\n", "the emit of `Ping`"},
        {"        u.y = u.x\n        spawn Blank\n", "the spawn of `Blank`"},
        {"        u.y = u.x\n        if u.x > 3:\n            destroy\n", "the destroy"},
        {"        u.y = u.x\n        add Marked to u\n", "the add of `Marked`"},
        {"        u.y = u.x\n        remove Marked from u\n", "the remove of `Marked`"},
        {"        u.y = u.x\n        set Stats on Board:\n            limit = 1\n", "the set of `Stats`"},
        {"        l.glow = fixed_tick.dt\n", "the phase payload read `fixed_tick.dt`"},
        {"        for e in query.hierarchy_preorder[Marked]():\n            u.y = 1\n",
         "the world scan `query.hierarchy_preorder`"},
        {"        u.y = roll()\n", "the call to `roll`, which is not pure"},
        {"        if input.down(Fire):\n            u.y = u.x\n", "the call to `input.down`, which is not pure"},
        {"        l.glow = l.glow * 0.9\n", "the read of written field `Look.glow`"},
        {"        u.y += 1\n", "the compound assignment to `Unit.y`"},
        {"        Board[Stats].limit = u.x\n", "the write to `Board[Stats].limit`, outside its own rows"},
    };
    for (const auto& [body, expected] : cases) {
        CAPTURE(body);
        CHECK(handler_reason(unary_rule(body), HandlerLevel::EveryActivation) == expected);
    }
}

TEST_CASE("phase handler levels: a write through a trait-match arm runs every activation", "[phase-handler-levels]") {
    CHECK(handler_reason("trait Aim:\n"
                         "    var target: entity_id\n"
                         "rule R:\n"
                         "    each: Unit as u, Aim as a\n"
                         "    on fixed_tick:\n"
                         "        match a.target:\n"
                         "            Shadow as s =>\n"
                         "                s.shade = u.x\n",
                         HandlerLevel::EveryActivation) == "the write to `s.shade`, outside its own rows");
}

TEST_CASE("phase handler levels: a read of a trait an extern rule writes runs every activation",
          "[phase-handler-levels]") {
    CHECK(handler_reason("extern rule Mover:\n"
                         "    each:\n"
                         "        Unit\n"
                         "    on fixed_tick:\n"
                         "        reads:\n"
                         "            Unit\n"
                         "        writes:\n"
                         "            Unit\n" +
                             unary_rule("        l.shade = u.x\n"),
                         HandlerLevel::EveryActivation) == "the read of `Unit`, which extern rule `Mover` writes");
}

TEST_CASE("phase handler levels: pass shapes that can't find a changed entity's rows are full",
          "[phase-handler-levels]") {
    constexpr auto full = HandlerLevel::Full;
    CHECK(handler_reason("rule R:\n"
                         "    each: Unit as u\n"
                         "    order by: u.id\n"
                         "    on fixed_tick:\n"
                         "        u.y = u.x\n",
                         full) == "`order by:`");
    CHECK(handler_reason("rule R:\n"
                         "    each: Unit as u\n"
                         "    limit: 3\n"
                         "    on fixed_tick:\n"
                         "        u.y = u.x\n",
                         full) == "`limit:`");
    CHECK(handler_reason(unary_rule("        u.y = Board[Stats].limit\n"), full) ==
          "the named entity read `Board[Stats]`");
    CHECK(handler_reason("rule R:\n"
                         "    pairs:\n"
                         "        a: Unit\n"
                         "        b: Shadow\n"
                         "    where:\n"
                         "        b[Shadow].id < a[Unit].id\n"
                         "    limit: 1 per b\n"
                         "    on fixed_tick:\n"
                         "        b[Shadow].shade = a[Unit].x\n",
                         full) == "the pair plan, which can't look up rows from both bindings");
    CHECK(handler_reason("rule R:\n"
                         "    pairs:\n"
                         "        a: Look\n"
                         "        b: Shadow\n"
                         "    where:\n"
                         "        b[Shadow].id == a[Look].shade\n"
                         "    limit: 1 per a, 1 per b\n"
                         "    on fixed_tick:\n"
                         "        b[Shadow].shade = 1\n"
                         "        a[Look].glow = 2.0\n",
                         full) == "the writes to both bindings");
    CHECK(handler_reason("rule R:\n"
                         "    pairs:\n"
                         "        a: Unit\n"
                         "        b: Shadow\n"
                         "    where:\n"
                         "        b[Shadow].id == a[Unit].id\n"
                         "    limit: 1 per a, 1 per b\n"
                         "    on fixed_tick:\n"
                         "        b[Shadow].shade = a[Unit].x\n",
                         full) == "`limit:`");
}

TEST_CASE("phase handler levels: a relation test with an end bound to the row is delta", "[phase-handler-levels]") {
    const auto analysis = analyze(
        "rule Bound:\n"
        "    each: Unit as u\n"
        "    where:\n"
        "        Link(self, _)\n"
        "    on fixed_tick:\n"
        "        u.y = u.x\n");
    CHECK(analysis.phase_level("Bound")->level == HandlerLevel::Delta);
    CHECK(handler_reason("rule R:\n"
                         "    each: Unit as u\n"
                         "    where:\n"
                         "        Link(Root, _)\n"
                         "    on fixed_tick:\n"
                         "        u.y = u.x\n",
                         HandlerLevel::Full) == "the relation test `Link`");
}

TEST_CASE("phase handler levels: a when: clause leaves the level", "[phase-handler-levels]") {
    const auto level = phase_level_of("rule R:\n"
                                      "    each: Unit as u\n"
                                      "    when:\n"
                                      "        Board[Stats].limit > 0\n"
                                      "    on fixed_tick:\n"
                                      "        u.y = u.x\n");
    REQUIRE(level.has_value());
    CHECK(level->level == HandlerLevel::Delta);
}

TEST_CASE("phase handler levels: a relation join does not make a pair handler delta", "[phase-handler-levels]") {
    CHECK(handler_reason("relation Cast:\n"
                         "    from: Unit\n"
                         "    to: Shadow\n"
                         "rule R:\n"
                         "    pairs:\n"
                         "        a: Unit\n"
                         "        b: Shadow\n"
                         "    where: Cast(a, b)\n"
                         "    limit: 1 per b\n"
                         "    on fixed_tick:\n"
                         "        b[Shadow].shade = a[Unit].x\n",
                         HandlerLevel::Full) == "the pair plan, which can't look up rows from both bindings");
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access)
