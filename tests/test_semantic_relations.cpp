// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity,bugprone-unchecked-optional-access)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "common/error_reporter.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "common/ast_expressions.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

using namespace cactus;

namespace {

const std::string kPrelude =
    "extern event frame:\n"
    "    dt: float\n"
    "phase fixed_tick:\n"
    "    from:\n"
    "        frame\n"
    "phase late:\n"
    "    after:\n"
    "        fixed_tick\n"
    "group links:\n"
    "    phase: fixed_tick\n"
    "pub extern event OrderGiven:\n"
    "    robot: entity_id\n"
    "    task: entity_id\n"
    "event Done\n"
    "trait Tile:\n"
    "    let x: int = 0\n"
    "    let height: float = 0.0\n"
    "trait Floor\n"
    "trait Heart\n"
    "trait Connected\n"
    "trait Robot:\n"
    "    var x: float = 0.0\n"
    "    var busy: bool = false\n"
    "trait Task:\n"
    "    var x: float = 0.0\n"
    "    var taken: bool = false\n"
    "trait Room\n"
    "trait Player\n"
    "trait Lens\n"
    "state Mood:\n"
    "    Calm\n"
    "    Angry\n"
    "relation Walk:\n"
    "    from: Tile\n"
    "    to: Tile\n"
    "    let cost: float = 1.0\n"
    "relation Bridge:\n"
    "    from: Tile\n"
    "    to: Tile\n"
    "relation Claim:\n"
    "    from: Robot one\n"
    "    to: Task one\n"
    "    let score: int = 0\n"
    "relation Owns:\n"
    "    from: Player\n"
    "    to: Room one\n"
    "relation Seen:\n"
    "    from: Robot\n"
    "    to: Task\n"
    "relation Assigned:\n"
    "    from: Robot one\n"
    "    to: Task\n"
    "    let score: float = 0.0\n"
    "relation Assignee:\n"
    "    from: Task\n"
    "    to: Robot one\n"
    "entity Boss:\n"
    "    Player\n";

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
    [[nodiscard]] const InferredHandlerContract& contract(const std::string& rule_name) const {
        const auto found = std::ranges::find_if(
            program.handler_contracts, [&](const auto& contract) { return contract.rule.local_name == rule_name; });
        REQUIRE(found != program.handler_contracts.end());
        return *found;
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
};

std::string describe(const Analysis& analysis) {
    std::string text;
    for (const auto& d : analysis.diagnostics) {
        text += std::to_string(d.location.line) + ": " + d.message + "\n";
    }
    return text;
}

Analysis analyze_source(const std::string& source, const ModuleImports& imports = {}) {
    Analysis analysis;
    ErrorReporter errors;
    Lexer lexer(source, "game.cactus", errors);
    Parser parser(lexer.tokenize(), errors);
    analysis.ast = std::make_unique<ProgramNode>(parser.parse_program());
    REQUIRE_FALSE(errors.has_errors());
    SemanticAnalyzer analyzer(errors);
    analysis.program     = analyzer.analyze(*analysis.ast, imports);
    analysis.diagnostics = errors.diagnostics();
    return analysis;
}

Analysis analyze(const std::string& body) {
    return analyze_source("module game\n" + kPrelude + body);
}

const std::string kTilePairs =
    "    pairs:\n"
    "        a: Tile\n"
    "        b: Tile\n";

const std::string kClaimPairs =
    "    pairs:\n"
    "        robot: Robot\n"
    "        task: Task\n";

bool has_command(const HandlerContract& contract, HandlerCommandKind kind, const std::string& table) {
    return std::ranges::any_of(contract.commands, [&](const InferredHandlerCommand& command) {
        return command.kind == kind && command.target.has_value() && command.target->local_name == table;
    });
}

SymbolId relation_id(const std::string& name) {
    return make_symbol_id(SymbolKind::Relation, "game", name);
}

}  // namespace

TEST_CASE("Relation endpoint limits accept row and mixed domains", "[relations][endpoint-limit]") {
    const std::string domains[] = {
        "    each: Seen as candidate\n",
        "    pairs:\n        candidate: Seen\n        actor: Robot\n",
        "    pairs:\n        candidate: Seen\n        witness: Seen\n"
        "    where: candidate.from == witness.from\n",
    };
    for (const auto& domain : domains) {
        for (const std::string count : {"1", "0", "-1", "3"}) {
            const auto result = analyze("rule Allocate:\n" + domain + "    limit: " + count +
                                        " per candidate.from, 1 per candidate.to\n"
                                        "    on fixed_tick:\n        let target = candidate.to\n");
            INFO(describe(result));
            CHECK(result.clean());
        }
    }
}

TEST_CASE("Relation endpoint limits prove direct claims", "[relations][endpoint-limit]") {
    const auto result = analyze(
        "rule Allocate:\n"
        "    each: Seen as candidate\n"
        "    where:\n"
        "        not Claim(candidate.from, _)\n"
        "        not Claim(_, candidate.to)\n"
        "    limit: 1 per candidate.from, 1 per candidate.to\n"
        "    on fixed_tick:\n"
        "        add Claim(candidate.from, candidate.to)\n");
    INFO(describe(result));
    CHECK(result.clean());
}

// ── Declarations ────────────────────────────────────────────────────────────

TEST_CASE("Relations: declarations resolve their ends and fields", "[semantic][relations]") {
    const auto analysis = analyze("");
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    REQUIRE(analysis.program.relations.contains("Walk"));
    const auto& walk = analysis.program.relations.at("Walk");
    CHECK(walk.symbol_id == relation_id("Walk"));
    CHECK(walk.from.trait == make_symbol_id(SymbolKind::Trait, "game", "Tile"));
    CHECK(walk.to.trait == make_symbol_id(SymbolKind::Trait, "game", "Tile"));
    REQUIRE(walk.fields.size() == 1);
    CHECK(walk.fields[0].type.kind == TypeKind::Float);
    CHECK(walk.fields[0].has_default);
    const auto& claim = analysis.program.relations.at("Claim");
    CHECK(claim.from.one);
    CHECK(claim.to.one);
}

TEST_CASE("Relations: an end resolves an imported trait", "[semantic][relations]") {
    ErrorReporter library_errors;
    Lexer lexer("module tf\npub trait WorldTransform\n", "tf.cactus", library_errors);
    Parser parser(lexer.tokenize(), library_errors);
    auto library_ast = parser.parse_program();
    SemanticAnalyzer library(library_errors);
    const auto library_program = library.analyze(library_ast);
    REQUIRE_FALSE(library_errors.has_errors());
    ImportedSymbols symbols;
    symbols.module_name = "tf";
    symbols.traits      = library_program.traits;
    ModuleImports imports;
    imports.add("tf", symbols);

    const auto analysis = analyze_source(
        "module game\n"
        "use tf\n"
        "relation Near:\n"
        "    from: tf.WorldTransform\n"
        "    to: tf.WorldTransform\n",
        imports);
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    CHECK(analysis.program.relations.at("Near").from.trait ==
          make_symbol_id(SymbolKind::Trait, "tf", "WorldTransform"));
}

namespace {

ImportedSymbols hidden_library() {
    ErrorReporter errors;
    Lexer lexer(
        "module lib\n"
        "pub trait Thing\n"
        "pub trait Port\n"
        "pub relation Hidden:\n"
        "    from: Thing\n"
        "    to: Port\n"
        "pub relation Owner:\n"
        "    from: Thing one\n"
        "    to: Port\n",
        "lib.cactus",
        errors);
    Parser parser(lexer.tokenize(), errors);
    auto ast = parser.parse_program();
    SemanticAnalyzer analyzer(errors);
    const auto program = analyzer.analyze(ast);
    REQUIRE_FALSE(errors.has_errors());
    ImportedSymbols symbols;
    symbols.module_name = "lib";
    symbols.traits      = program.traits;
    symbols.relations   = program.relations;
    return symbols;
}

Analysis analyze_with_library(const ImportedSymbols& library, const std::string& body) {
    ModuleImports imports;
    imports.add("lib", library);
    return analyze_source("module game\nuse lib\n" + kPrelude + "entity One:\n    lib.Thing\nentity View:\n    lib.Port\n" +
                              body,
                          imports);
}

std::string library_keeper(const std::string& relation) {
    return "rule HideAll:\n"
           "    pairs:\n"
           "        a: lib.Thing\n"
           "        b: lib.Port\n"
           "    group: links\n"
           "    keep lib." +
           relation + "(a, b)\n";
}

}  // namespace

TEST_CASE("Relations: a rule may keep an imported relation", "[semantic][relations][rule-keep]") {
    const auto analysis = analyze_with_library(hidden_library(), library_keeper("Hidden"));
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    CHECK(analysis.program.imported_keepers.at("lib.Hidden") == make_symbol_id(SymbolKind::Rule, "game", "HideAll"));
}

TEST_CASE("Relations: imported keep errors", "[semantic][relations][rule-keep]") {
    SECTION("its module keeps it") {
        auto library                             = hidden_library();
        library.relations.at("Hidden").kept_by = "LibKeeper";
        const auto analysis                      = analyze_with_library(library, library_keeper("Hidden"));
        CHECK(analysis.has("can't keep 'lib.Hidden': it is kept by rule 'LibKeeper' in module 'lib'"));
    }
    SECTION("a one end") {
        const auto analysis = analyze_with_library(hidden_library(), library_keeper("Owner"));
        CHECK(analysis.has("can't keep 'lib.Owner': it marks an end `one`"));
    }
    SECTION("another rule of the module adds rows") {
        const auto analysis = analyze_with_library(hidden_library(),
                                                   library_keeper("Hidden") +
                                                       "rule Hide:\n"
                                                       "    pairs:\n"
                                                       "        a: lib.Thing\n"
                                                       "        b: lib.Port\n"
                                                       "    on fixed_tick:\n"
                                                       "        add lib.Hidden(a, b)\n");
        CHECK(analysis.has("'Hidden' is kept by rule 'HideAll'; rule 'Hide' can't change it"));
    }
}

TEST_CASE("Relations: invalid ends and clashes are rejected", "[semantic][relations]") {
    SECTION("unknown trait") {
        const auto analysis = analyze(
            "relation Bad:\n"
            "    from: Ghost\n"
            "    to: Tile\n");
        CHECK(analysis.has("unknown trait 'Ghost' at the `from:` end of relation 'Bad'"));
    }
    SECTION("state variant") {
        const auto analysis = analyze(
            "relation Bad:\n"
            "    from: Tile\n"
            "    to: Mood.Calm\n");
        CHECK(analysis.has("the `to:` end of relation 'Bad' can't name state variant 'Mood.Calm'"));
    }
    SECTION("projected trait") {
        const auto analysis = analyze(
            "relation Bad:\n"
            "    from: Lens\n"
            "    to: Tile\n"
            "rule Show:\n"
            "    each: Tile\n"
            "    on fixed_tick:\n"
            "        project Lens\n");
        CHECK(analysis.has("the `from:` end of relation 'Bad' can't name projected trait 'Lens'"));
    }
    SECTION("name clash") {
        const auto analysis = analyze("trait Walk\n");
        CHECK(analysis.has("duplicate module-scope declaration 'Walk'"));
    }
    SECTION("field default type") {
        const auto analysis = analyze(
            "relation Bad:\n"
            "    from: Tile\n"
            "    to: Tile\n"
            "    let cost: float = true\n");
        CHECK(analysis.has("default value type 'bool' does not match field type 'float'"));
    }
}
// ── Row bindings ────────────────────────────────────────────────────────────

TEST_CASE("Relations: a pair rule joins an entity to a row", "[semantic][relations]") {
    const auto analysis = analyze(
        "rule FollowWalk:\n"
        "    pairs:\n"
        "        t: Tile\n"
        "        r: Walk\n"
        "    where:\n"
        "        r.from == t\n"
        "        r.cost > 0.5\n"
        "    on fixed_tick:\n"
        "        emit Done to r.to\n");
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& rule = analysis.rule("FollowWalk");
    REQUIRE(rule.pairs->bindings[1].resolved_relation_id.has_value());
    CHECK(*rule.pairs->bindings[1].resolved_relation_id == relation_id("Walk"));
}

TEST_CASE("Relations: a unary row domain", "[semantic][relations]") {
    const auto analysis = analyze(
        "rule Finish:\n"
        "    each: Claim as claim\n"
        "    order by:\n"
        "        claim.score desc\n"
        "    where:\n"
        "        claim.score >= 0\n"
        "    limit: 3\n"
        "    on fixed_tick:\n"
        "        emit Done to claim.from\n"
        "        remove Claim(claim.from, claim.to)\n");
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& rule = analysis.rule("Finish");
    REQUIRE(rule.rows.has_value());
    CHECK(rule.rows->alias == "claim");
    CHECK(rule.rows->relation == relation_id("Claim"));
    CHECK(rule.filter.entries.empty());
}

TEST_CASE("Relations: row binding errors", "[semantic][relations]") {
    SECTION("write to a row field") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Walk as r\n"
            "    on fixed_tick:\n"
            "        r.cost = 2.0\n");
        CHECK(analysis.has("relation rows are read-only; replace the row with `add Walk(a, b):`"));
    }
    SECTION("brackets on a row") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    pairs:\n"
            "        t: Tile\n"
            "        r: Walk\n"
            "    where:\n"
            "        r[Tile].x == 1\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(analysis.has("'r' is a relation row; join a `Tile` binding on `r.from` or `r.to`"));
    }
    SECTION("row as an emit target") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Walk as r\n"
            "    on fixed_tick:\n"
            "        emit Done to r\n");
        CHECK(analysis.has("'r' is a relation row, not an entity; use `r.from` or `r.to`"));
    }
    SECTION("row as a command target") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Walk as r\n"
            "    on fixed_tick:\n"
            "        destroy r\n");
        CHECK(analysis.has("'r' is a relation row, not an entity; use `r.from` or `r.to`"));
    }
    SECTION("unknown row field") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Walk as r\n"
            "    where:\n"
            "        r.speed > 1.0\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(analysis.has("relation 'Walk' has no field 'speed'"));
    }
    SECTION("two row bindings") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    pairs:\n"
            "        r1: Walk\n"
            "        r2: Bridge\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(analysis.has("top-level endpoint equality"));
    }
    SECTION("relation mixed with traits") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    pairs:\n"
            "        t: Tile\n"
            "        r:\n"
            "            Walk\n"
            "            Tile\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(analysis.has("a row binding has exactly one relation entry"));
    }
    SECTION("unary row domain needs an alias") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Walk\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(analysis.has("`each: Walk` binds relation rows; name them with `as`"));
    }
    SECTION("unary row domain with without:") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Walk as r\n"
            "    without: Floor\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(analysis.has("a relation row domain takes no `without:`"));
    }
    SECTION("relation mixed with traits in each:") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each:\n"
            "        Walk as r\n"
            "        Tile\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(analysis.has("a relation row domain has exactly one relation entry"));
    }
    SECTION("self in a row domain") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Walk as r\n"
            "    on fixed_tick:\n"
            "        emit Done to self\n");
        CHECK(analysis.has("`self` is unavailable in a relation row domain"));
    }
    SECTION("reduce on a row domain") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    pairs:\n"
            "        t: Tile\n"
            "        r: Walk\n"
            "    reduce per t:\n"
            "        n = count()\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(analysis.has("`reduce:` can't run over relation rows"));
    }
    SECTION("keep on a row domain") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Walk as r\n"
            "    group: links\n"
            "    keep Floor\n");
        CHECK(analysis.has("`keep` can't run over relation rows"));
    }
}

// ── Relation tests ──────────────────────────────────────────────────────────

namespace {

const RelationTestExpr* first_relation_test(const ExprNode& expr) {
    const RelationTestExpr* found = nullptr;
    visit_expression(expr, [&found](const ExprNode& node) {
        if (const auto* test = std::get_if<RelationTestExpr>(&node.expr); test != nullptr && found == nullptr) {
            found = test;
        }
    });
    return found;
}

}  // namespace

TEST_CASE("Relations: a call naming a relation is a bool test", "[semantic][relations]") {
    const auto analysis = analyze(
        "rule Linked:\n"
        "    pairs:\n"
        "        a: Tile\n"
        "        b: Tile\n"
        "    where:\n"
        "        Walk(a, b) or Bridge(a, b)\n"
        "        Walk(b, a)\n"
        "        Walk(a, _) and not Bridge(_, b)\n"
        "    on fixed_tick:\n"
        "        emit Done to a\n");
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& predicates = analysis.rule("Linked").where_clause->predicates;
    const auto* inverse    = first_relation_test(*predicates[1]);
    REQUIRE(inverse != nullptr);
    CHECK(inverse->relation == relation_id("Walk"));
    CHECK(dotted_name_of(*inverse->from) == "b");
    const auto* wildcard = first_relation_test(*predicates[2]);
    REQUIRE(wildcard != nullptr);
    CHECK(wildcard->from != nullptr);
    CHECK(wildcard->to == nullptr);
}

TEST_CASE("Relations: a test in when: reads named entities", "[semantic][relations]") {
    const auto analysis = analyze(
        "entity Spot:\n"
        "    Room\n"
        "rule Watch:\n"
        "    each: Robot\n"
        "    when:\n"
        "        not Owns(Boss, Spot)\n"
        "    on fixed_tick:\n"
        "        emit Done\n");
    INFO(describe(analysis));
    CHECK(analysis.clean());
}

TEST_CASE("Relations: relation test errors", "[semantic][relations]") {
    SECTION("both wildcards") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Robot\n"
            "    where:\n"
            "        Claim(_, _)\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(analysis.has("`Claim(_, _)` tests nothing; name at least one end"));
    }
    SECTION("in a handler body") {
        const auto analysis = analyze(
            "rule Bad:\n" + kClaimPairs +
            "    on fixed_tick:\n"
            "        if Claim(robot, task):\n"
            "            emit Done\n");
        CHECK(analysis.has("a relation test is allowed only in `where:` and `when:`; move `Claim(...)` into `where:`"));
    }
    SECTION("in a keep field") {
        const auto analysis = analyze(
            "trait Mark:\n"
            "    let linked: bool = false\n"
            "rule Bad:\n"
            "    each: Tile\n"
            "    group: links\n"
            "    keep Mark:\n"
            "        linked = Walk(self, self)\n");
        CHECK(analysis.has("a relation test is allowed only in `where:` and `when:`"));
    }
    SECTION("wrong argument count") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Robot\n"
            "    where:\n"
            "        Claim(self)\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(analysis.has("a relation test takes two entities: `Claim(from, to)`"));
    }
    SECTION("non-entity argument") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Robot\n"
            "    where:\n"
            "        Claim(self, 3)\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(analysis.has("relation test arguments must be of type 'entity_id', got 'int'"));
    }
}

// ── Kept relations ──────────────────────────────────────────────────────────

namespace {

std::string walk_keeper(const std::string& keep_line, const std::string& pairs = kTilePairs) {
    return "rule WalkLinks:\n" + pairs +
           "    group: links\n"
           "    where:\n"
           "        a != b\n" +
           keep_line;
}

}  // namespace

TEST_CASE("Relations: a pair rule keeps a relation", "[semantic][relations][rule-keep]") {
    const auto analysis = analyze(walk_keeper(
        "    keep Walk(a, b):\n"
        "        cost = a[Tile].height + b[Tile].height\n"));
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& rule = analysis.rule("WalkLinks");
    CHECK(rule.keep->resolved_target == relation_id("Walk"));
    CHECK(analysis.program.relations.at("Walk").kept_by == "WalkLinks");
    const auto& contract = analysis.contract("WalkLinks");
    CHECK(has_command(contract, HandlerCommandKind::Add, "Walk"));
    CHECK(has_command(contract, HandlerCommandKind::Remove, "Walk"));
}

TEST_CASE("Relations: a relation keep may pass its bindings in either order", "[semantic][relations][rule-keep]") {
    const auto analysis = analyze(walk_keeper("    keep Walk(b, a)\n"));
    INFO(describe(analysis));
    CHECK(analysis.clean());
}

TEST_CASE("Relations: relation keep errors", "[semantic][relations][rule-keep]") {
    SECTION("arguments other than the two bindings") {
        const auto analysis = analyze(walk_keeper("    keep Walk(a, a)\n"));
        CHECK(analysis.has("the arguments of `keep Walk(...)` must be the rule's two bindings 'a' and 'b'"));
    }
    SECTION("binding lacks the end trait") {
        const auto analysis = analyze(walk_keeper("    keep Walk(a, b)\n",
                                                  "    pairs:\n"
                                                  "        a: Floor\n"
                                                  "        b: Tile\n"));
        CHECK(analysis.has("'a' must select `Tile` to be the `from` end of `Walk`"));
    }
    SECTION("reduced rule") {
        const auto analysis = analyze(
            "rule Bad:\n" + kTilePairs +
            "    group: links\n"
            "    reduce per a:\n"
            "        n = count()\n"
            "    keep Walk(a, b)\n");
        CHECK(analysis.has("a reduced relation keep needs the `per` binding 'a' and a `best` reducer"));
    }
    SECTION("unary rule") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Tile\n"
            "    group: links\n"
            "    keep Walk(a, b)\n");
        CHECK(analysis.has("a relation keep needs a `pairs:` rule"));
    }
    SECTION("a kept relation can't mark one") {
        const auto analysis = analyze(
            "rule Bad:\n" + kClaimPairs +
            "    group: links\n"
            "    keep Claim(robot, task)\n");
        CHECK(analysis.has("kept relation 'Claim' can't mark an end `one`"));
    }
    SECTION("two keepers") {
        const auto analysis = analyze(walk_keeper("    keep Walk(a, b)\n") + "rule Again:\n" + kTilePairs +
                                      "    group: links\n"
                                      "    keep Walk(a, b)\n");
        CHECK(analysis.has("'Walk' is kept by both 'WalkLinks' and 'Again'"));
    }
    SECTION("add of a kept relation") {
        const auto analysis = analyze(walk_keeper("    keep Walk(a, b)\n") + "rule Adder:\n" + kTilePairs +
                                      "    on fixed_tick:\n"
                                      "        add Walk(a, b)\n");
        CHECK(analysis.has("'Walk' is kept by rule 'WalkLinks'; rule 'Adder' can't change it"));
    }
    SECTION("remove of a kept relation") {
        const auto analysis = analyze(walk_keeper("    keep Walk(a, b)\n") + "rule Remover:\n" + kTilePairs +
                                      "    on fixed_tick:\n"
                                      "        remove Walk(a, _)\n");
        CHECK(analysis.has("'Walk' is kept by rule 'WalkLinks'; rule 'Remover' can't change it"));
    }
    SECTION("a trait named with bindings") {
        const auto analysis = analyze(walk_keeper("    keep Floor(a, b)\n"));
        CHECK(analysis.has("'Floor' is not a relation; `keep Floor(...)` needs one"));
    }
    SECTION("a relation named without bindings") {
        const auto analysis = analyze(walk_keeper("    keep Walk on a\n"));
        CHECK(analysis.has("`keep Walk` keeps a relation; write `keep Walk(a, b)`"));
    }
    SECTION("unknown field") {
        const auto analysis = analyze(walk_keeper(
            "    keep Walk(a, b):\n"
            "        speed = 1.0\n"));
        CHECK(analysis.has("unknown field 'speed' in `keep Walk(a, b)`"));
    }
    SECTION("condition") {
        const auto analysis = analyze(walk_keeper("    keep Walk(a, b) if true\n"));
        CHECK(analysis.has("`if` works only on a `reduce per` keep"));
    }
}

namespace {

// Each robot's nearest task by `best`, kept as the given clause lines.
std::string winner_keeper(const std::string& keep_lines, const std::string& reducers = "") {
    return "rule Nearest:\n" + kClaimPairs +
           "    group: links\n"
           "    where:\n"
           "        task[Task].x >= robot[Robot].x\n"
           "    reduce per robot:\n"
           "        top = best(task, by = 0.0 - task[Task].x)\n" +
           reducers + keep_lines;
}

}  // namespace

TEST_CASE("Relations: a reduced rule keeps the best winner as a relation", "[semantic][relations][rule-keep]") {
    SECTION("per binding first, with fields from the aggregates") {
        const auto analysis = analyze(winner_keeper("    keep Assigned(robot, top):\n"
                                                    "        score = nearest\n",
                                                    "        nearest = min(task[Task].x)\n"));
        INFO(describe(analysis));
        REQUIRE(analysis.clean());
        CHECK(analysis.program.relations.at("Assigned").kept_by == "Nearest");
        const auto& contract = analysis.contract("Nearest");
        CHECK(has_command(contract, HandlerCommandKind::Add, "Assigned"));
        CHECK(has_command(contract, HandlerCommandKind::Remove, "Assigned"));
    }
    SECTION("winner first, `one` on the per end") {
        const auto analysis = analyze(winner_keeper("    keep Assignee(top, robot)\n"));
        INFO(describe(analysis));
        CHECK(analysis.clean());
    }
    SECTION("`one` on the winner end") {
        const auto analysis = analyze(winner_keeper("    keep Claim(robot, top)\n"));
        CHECK(analysis.has("kept relation 'Claim' can't mark its `to` end `one`: two groups can share a winner"));
        CHECK_FALSE(analysis.has("can't mark its `from` end"));
    }
    SECTION("both bindings") {
        const auto analysis = analyze(winner_keeper("    keep Seen(robot, task)\n"));
        CHECK(analysis.has("a reduced relation keep needs the `per` binding 'robot' and a `best` reducer"));
    }
    SECTION("an aggregate that is not best") {
        const auto analysis = analyze(winner_keeper("    keep Seen(robot, n)\n", "        n = count()\n"));
        CHECK(analysis.has("a reduced relation keep needs the `per` binding 'robot' and a `best` reducer"));
    }
    SECTION("the winner's binding lacks the end trait") {
        const auto analysis = analyze(winner_keeper("    keep Seen(top, robot)\n"));
        CHECK(analysis.has("'top' must select `Robot` to be the `from` end of `Seen`"));
    }
    SECTION("a field reads the eliminated binding") {
        const auto analysis = analyze(winner_keeper("    keep Assigned(robot, top):\n"
                                                    "        score = task[Task].x\n"));
        CHECK(analysis.has("'task' is not available after `reduce:`"));
    }
    SECTION("condition") {
        const auto analysis = analyze(winner_keeper("    keep Seen(robot, top) if true\n"));
        CHECK(analysis.has("`if` works only on a `reduce per` keep of a trait"));
    }
}

TEST_CASE("Relations: keep loops through relations", "[semantic][relations][rule-keep]") {
    SECTION("keeper tests its own relation") {
        const auto analysis = analyze(
            "relation Reach:\n"
            "    from: Tile\n"
            "    to: Tile\n"
            "rule ReachLinks:\n" +
            kTilePairs +
            "    group: links\n"
            "    where:\n"
            "        Reach(a, _) or a == b\n"
            "    keep Reach(a, b)\n");
        CHECK(analysis.has("keep rule 'ReachLinks' reads its own kept relation 'Reach'"));
    }
    SECTION("a trait kept from a relation") {
        const auto analysis = analyze(walk_keeper("    keep Walk(a, b)\n") +
                                      "entity Core:\n"
                                      "    Tile\n"
                                      "    Heart\n"
                                      "rule ConnectedFact:\n"
                                      "    each: Tile\n"
                                      "    group: links\n"
                                      "    where:\n"
                                      "        Walk(Core, self)\n"
                                      "    keep Connected\n");
        INFO(describe(analysis));
        CHECK(analysis.clean());
    }
    SECTION("two relation keepers read each other") {
        const auto analysis = analyze(
            "relation Left:\n"
            "    from: Tile\n"
            "    to: Tile\n"
            "relation Right:\n"
            "    from: Tile\n"
            "    to: Tile\n"
            "rule LeftLinks:\n" +
            kTilePairs +
            "    group: links\n"
            "    where:\n"
            "        not Right(a, b)\n"
            "    keep Left(a, b)\n"
            "rule RightLinks:\n" +
            kTilePairs +
            "    group: links\n"
            "    where:\n"
            "        Left(b, a)\n"
            "    keep Right(a, b)\n");
        CHECK(analysis.has("keep rules form a loop through their kept relations: 'LeftLinks'"));
    }
}

// ── Stored relation commands ────────────────────────────────────────────────

TEST_CASE("Relations: add and remove of a stored relation", "[semantic][relations]") {
    const auto analysis = analyze(
        "rule Link:\n" + kClaimPairs +
        "    on fixed_tick:\n"
        "        add Seen(robot, task)\n"
        "        add Walk(robot, robot):\n"
        "            cost = 2.0\n"
        "        remove Seen(robot, _)\n"
        "        remove Seen(_, task)\n");
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& contract = analysis.contract("Link");
    CHECK(has_command(contract, HandlerCommandKind::Add, "Seen"));
    CHECK(has_command(contract, HandlerCommandKind::Add, "Walk"));
    CHECK(has_command(contract, HandlerCommandKind::Remove, "Seen"));
    CHECK_FALSE(contract.reads.contains(relation_id("Seen")));
    CHECK_FALSE(contract.writes.contains(relation_id("Seen")));
}

TEST_CASE("Relations: stored command errors", "[semantic][relations]") {
    SECTION("non-entity argument") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Robot\n"
            "    on fixed_tick:\n"
            "        add Seen(self, 3)\n");
        CHECK(analysis.has("relation row arguments must be of type 'entity_id', got 'int'"));
    }
    SECTION("wildcard in add") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Robot\n"
            "    on fixed_tick:\n"
            "        add Seen(self, _)\n");
        CHECK(analysis.has("`_` is allowed only in `remove` and in relation tests"));
    }
    SECTION("not a relation") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Robot\n"
            "    on fixed_tick:\n"
            "        add Floor(self, self)\n");
        CHECK(analysis.has("unknown relation 'Floor'"));
    }
    SECTION("unknown field") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Tile\n"
            "    on fixed_tick:\n"
            "        add Walk(self, self):\n"
            "            speed = 1.0\n");
        CHECK(analysis.has("unknown field 'speed' in `add Walk(...)`"));
    }
    SECTION("field type") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Tile\n"
            "    on fixed_tick:\n"
            "        add Walk(self, self):\n"
            "            cost = true\n");
        CHECK(analysis.has("type mismatch for field 'cost' in `add Walk(...)`"));
    }
    SECTION("required field") {
        const auto analysis = analyze(
            "relation Priced:\n"
            "    from: Tile\n"
            "    to: Tile\n"
            "    let price: int\n"
            "rule Bad:\n"
            "    each: Tile\n"
            "    on fixed_tick:\n"
            "        add Priced(self, self)\n");
        CHECK(analysis.has("required field 'price' must be supplied in `add Priced(...)`"));
    }
    SECTION("command in a func") {
        const auto analysis = analyze(
            "func link(a: entity_id, b: entity_id) int:\n"
            "    remove Seen(a, b)\n"
            "    return 1\n");
        CHECK_FALSE(analysis.clean());
    }
}

// ── The `one` proof ─────────────────────────────────────────────────────────

namespace {

std::string claim_rule(const std::string& name,
                       const std::string& limit,
                       const std::string& where,
                       const std::string& trigger = "fixed_tick") {
    return "rule " + name + ":\n" + kClaimPairs + "    order by:\n        robot[Robot].x - task[Task].x asc\n" + where +
           limit + "    on " + trigger + ":\n        add Claim(robot, task)\n";
}

const std::string kBothLimits    = "    limit: 1 per robot, 1 per task\n";
const std::string kBothFreeTests = "    where:\n        not Claim(robot, _)\n        not Claim(_, task)\n";

}  // namespace

TEST_CASE("Relations: a proven claim is accepted", "[semantic][relations][one]") {
    const auto analysis = analyze(claim_rule("Assign", kBothLimits, kBothFreeTests));
    INFO(describe(analysis));
    CHECK(analysis.clean());
}

TEST_CASE("Relations: the free tests may sit in an and chain", "[semantic][relations][one]") {
    const auto analysis = analyze(claim_rule(
        "Assign", kBothLimits, "    where:\n        not Claim(robot, _) and not Claim(_, task) and robot != task\n"));
    INFO(describe(analysis));
    CHECK(analysis.clean());
}

TEST_CASE("Relations: a unary owner is proven", "[semantic][relations][one]") {
    const auto analysis = analyze(
        "rule Claim1:\n"
        "    each: Room\n"
        "    where:\n"
        "        not Owns(_, self)\n"
        "    on fixed_tick:\n"
        "        add Owns(Boss, self)\n");
    INFO(describe(analysis));
    CHECK(analysis.clean());
}

TEST_CASE("Relations: unproven adds of one ends", "[semantic][relations][one]") {
    SECTION("missing limit part") {
        const auto analysis = analyze(claim_rule("Assign", "    limit: 1 per robot\n", kBothFreeTests));
        CHECK(analysis.has("the `to` end of `Claim` is `one` and `task` is not limited to one"));
        CHECK(analysis.has("a proven add of `Claim` has `limit: 1 per robot, 1 per task`"));
    }
    SECTION("limit not provably one") {
        const auto analysis = analyze(claim_rule("Assign", "    limit: 1 per robot, 2 per task\n", kBothFreeTests));
        CHECK(analysis.has("the `to` end of `Claim` is `one` and `task` is not limited to one"));
    }
    SECTION("missing existence test") {
        const auto analysis =
            analyze(claim_rule("Assign", kBothLimits, "    where:\n        not Claim(_, task)\n"));
        CHECK(analysis.has("the `from` end of `Claim` is `one` and `where:` lacks `not Claim(robot, _)`"));
    }
    SECTION("an or does not prove the test") {
        const auto analysis = analyze(claim_rule(
            "Assign", kBothLimits, "    where:\n        not Claim(robot, _) or robot == task\n        not Claim(_, task)\n"));
        CHECK(analysis.has("`where:` lacks `not Claim(robot, _)`"));
    }
    SECTION("event trigger") {
        const auto analysis = analyze(claim_rule("Assign", kBothLimits, kBothFreeTests, "OrderGiven"));
        CHECK(analysis.has("its handler runs on 'OrderGiven', which can run more than once per activation"));
        CHECK(analysis.has("record the order as a trait and claim in a phase rule"));
    }
    SECTION("two adders in one phase") {
        const auto analysis = analyze(claim_rule("ClaimA", kBothLimits, kBothFreeTests) +
                                      claim_rule("ClaimB", kBothLimits, kBothFreeTests));
        CHECK(analysis.has("rules 'ClaimA' and 'ClaimB' both add `Claim` in phase 'fixed_tick'"));
    }
    SECTION("adders in different phases") {
        const auto analysis = analyze(claim_rule("ClaimA", kBothLimits, kBothFreeTests) +
                                      claim_rule("ClaimB", kBothLimits, kBothFreeTests, "late"));
        INFO(describe(analysis));
        CHECK(analysis.clean());
    }
    SECTION("unary end that is not self") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Room\n"
            "    where:\n"
            "        not Owns(_, Boss)\n"
            "    on fixed_tick:\n"
            "        add Owns(self, Boss)\n");
        CHECK(analysis.has("the `to` end of `Owns` is `one` and `Boss` is not `self` or a pair binding limited to one"));
    }
    SECTION("other argument computed") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    each: Room\n"
            "    where:\n"
            "        not Owns(_, self)\n"
            "    on fixed_tick:\n"
            "        let owner = Boss\n"
            "        add Owns(owner, self)\n");
        CHECK(analysis.has("the other argument of `add Owns(...)` must be a pair binding, `self`, a named entity or a constant"));
    }
}

// ── Two-sided limit ─────────────────────────────────────────────────────────

TEST_CASE("Relations: two-sided limit checks", "[semantic][relations][rule-limit]") {
    SECTION("two parts on one binding") {
        const auto analysis = analyze(
            "rule Bad:\n" + kClaimPairs +
            "    limit: 1 per robot, 2 per robot\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(analysis.has("the two parts of `limit:` must name different bindings"));
    }
    SECTION("a part on a row binding") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    pairs:\n"
            "        t: Tile\n"
            "        r: Walk\n"
            "    limit: 1 per t, 1 per r\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(analysis.has("names a relation row"));
    }
    SECTION("a one-sided part on a row binding") {
        const auto analysis = analyze(
            "rule Bad:\n"
            "    pairs:\n"
            "        t: Tile\n"
            "        r: Walk\n"
            "    limit: 1 per r\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(analysis.has("names a relation row"));
    }
    SECTION("each count reads only its own binding") {
        const auto ok = analyze(
            "rule Fine:\n" + kTilePairs +
            "    limit: a[Tile].x per a, b[Tile].x per b\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        INFO(describe(ok));
        CHECK(ok.clean());
        const auto bad = analyze(
            "rule Bad:\n" + kTilePairs +
            "    limit: 1 per a, a[Tile].x per b\n"
            "    on fixed_tick:\n"
            "        emit Done\n");
        CHECK(bad.has("a `per b` count may only read 'b'"));
    }
    SECTION("both bindings writable under one and one") {
        const auto analysis = analyze(
            "rule Pick:\n" + kClaimPairs +
            "    limit: 1 per robot, 1 per task\n"
            "    on fixed_tick:\n"
            "        robot[Robot].busy = true\n"
            "        task[Task].taken = true\n");
        INFO(describe(analysis));
        CHECK(analysis.clean());
        const auto& limit = *analysis.rule("Pick").limit;
        CHECK(limit.parts[0].provably_one);
        CHECK(limit.parts[1].provably_one);
    }
    SECTION("only the provably-one binding is writable") {
        const auto analysis = analyze(
            "rule Pick:\n" + kClaimPairs +
            "    limit: 1 per robot, 2 per task\n"
            "    on fixed_tick:\n"
            "        robot[Robot].busy = true\n"
            "        task[Task].taken = true\n");
        CHECK(analysis.has("pair-bound durable traits are read-only"));
        CHECK(std::ranges::count_if(analysis.diagnostics, [](const Diagnostic& d) {
                  return d.level == DiagnosticLevel::Error;
              }) == 1);
    }
}

// ── Contracts ───────────────────────────────────────────────────────────────

namespace {

std::size_t edges_between(const Analysis& analysis, const std::string& first, const std::string& second) {
    return static_cast<std::size_t>(
        std::ranges::count_if(analysis.program.execution_graph.schedule_edges, [&](const ScheduleEdge& edge) {
            const auto& before = edge.before.rule.local_name;
            const auto& after  = edge.after.rule.local_name;
            return (before == first && after == second) || (before == second && after == first);
        }));
}

}  // namespace

TEST_CASE("Relations: tests and row bindings are relation reads", "[semantic][relations][contracts]") {
    SECTION("a test reads the relation and no field") {
        const auto analysis = analyze(
            "rule Pick:\n" + kClaimPairs +
            "    where:\n"
            "        not Claim(robot, _)\n"
            "    on fixed_tick:\n"
            "        emit Done to robot\n");
        INFO(describe(analysis));
        const auto& contract = analysis.contract("Pick");
        CHECK(contract.reads.contains(relation_id("Claim")));
        REQUIRE(contract.read_fields.contains(relation_id("Claim")));
        CHECK_FALSE(contract.read_fields.at(relation_id("Claim")).all);
        CHECK(contract.read_fields.at(relation_id("Claim")).fields.empty());
    }
    SECTION("a row field read names its field") {
        const auto analysis = analyze(
            "rule Costs:\n"
            "    each: Walk as r\n"
            "    on fixed_tick:\n"
            "        emit Done to r.from\n"
            "        let c = r.cost\n");
        INFO(describe(analysis));
        REQUIRE(analysis.clean());
        const auto& contract = analysis.contract("Costs");
        CHECK(contract.domain_kind == HandlerDomainKind::Rows);
        REQUIRE(contract.pair_bindings.size() == 1);
        CHECK(contract.pair_bindings[0].relation == relation_id("Walk"));
        CHECK(contract.read_fields.at(relation_id("Walk")).fields == std::set<std::string>{"cost"});
    }
    SECTION("a pair row binding") {
        const auto analysis = analyze(
            "rule Follow:\n"
            "    pairs:\n"
            "        t: Tile\n"
            "        r: Walk\n"
            "    where:\n"
            "        r.from == t\n"
            "    on fixed_tick:\n"
            "        emit Done to t\n");
        INFO(describe(analysis));
        const auto& contract = analysis.contract("Follow");
        CHECK(contract.domain_kind == HandlerDomainKind::Pair);
        CHECK(contract.pair_bindings[1].relation == relation_id("Walk"));
        CHECK(contract.pair_bindings[1].required_traits.empty());
        CHECK(contract.reads.contains(relation_id("Walk")));
    }
}

TEST_CASE("Relations: a keeper and its readers order like a kept trait's", "[semantic][relations][contracts]") {
    const std::string reader =
        "rule Reader:\n" + kTilePairs +
        "    where:\n"
        "        Walk(a, b)\n"
        "    on fixed_tick:\n"
        "        emit Done to a\n";
    const auto relation = analyze(walk_keeper("    keep Walk(a, b)\n") + reader);
    INFO(describe(relation));
    REQUIRE(relation.clean());
    const auto trait = analyze(
        "rule FloorFact:\n"
        "    each: Tile\n"
        "    group: links\n"
        "    keep Floor\n"
        "rule Reader:\n"
        "    each:\n"
        "        Tile\n"
        "        Floor\n"
        "    on fixed_tick:\n"
        "        emit Done\n");
    INFO(describe(trait));
    REQUIRE(trait.clean());
    CHECK(edges_between(relation, "WalkLinks", "Reader") == edges_between(trait, "FloorFact", "Reader"));
}

TEST_CASE("Relations: unordered relation commands race like trait commands", "[semantic][relations][contracts]") {
    SECTION("add and remove") {
        const auto analysis = analyze("rule A:\n" + kClaimPairs +
                                      "    on fixed_tick:\n"
                                      "        add Seen(robot, task)\n"
                                      "rule B:\n" +
                                      kClaimPairs +
                                      "    on fixed_tick:\n"
                                      "        remove Seen(robot, _)\n");
        CHECK(analysis.has("on commands game.Seen: add / remove;"));
    }
    SECTION("two field adds") {
        const auto analysis = analyze("rule A:\n" + kTilePairs +
                                      "    on fixed_tick:\n"
                                      "        add Walk(a, b):\n"
                                      "            cost = 1.0\n"
                                      "rule B:\n" +
                                      kTilePairs +
                                      "    on fixed_tick:\n"
                                      "        add Walk(b, a):\n"
                                      "            cost = 2.0\n");
        CHECK(analysis.has("on commands game.Walk: add / add;"));
    }
    SECTION("two fieldless adds, because rows keep their order") {
        const auto analysis = analyze("rule A:\n" + kClaimPairs +
                                      "    on fixed_tick:\n"
                                      "        add Seen(robot, task)\n"
                                      "rule B:\n" +
                                      kClaimPairs +
                                      "    on fixed_tick:\n"
                                      "        add Seen(robot, task)\n");
        CHECK(analysis.has("on commands game.Seen: add / add;"));
    }
}

TEST_CASE("Relations: an extern rule may read a relation", "[semantic][relations][contracts]") {
    const auto analysis = analyze(walk_keeper("    keep Walk(a, b)\n") +
                                  "extern rule DrawTiles:\n"
                                  "    each: Tile\n"
                                  "    group: links\n"
                                  "    on fixed_tick:\n"
                                  "        reads:\n"
                                  "            Tile\n"
                                  "            Walk\n"
                                  "        effects:\n"
                                  "            graphics\n");
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& graph = analysis.program.execution_graph;
    const auto node   = std::ranges::find_if(
        graph.handlers, [](const HandlerNode& handler) { return handler.identity.rule.local_name == "DrawTiles"; });
    REQUIRE(node != graph.handlers.end());
    CHECK(node->contract.reads.contains(relation_id("Walk")));
    const auto trait = analyze(
        "rule FloorFact:\n"
        "    each: Tile\n"
        "    group: links\n"
        "    keep Floor\n"
        "extern rule DrawTiles:\n"
        "    each: Tile\n"
        "    group: links\n"
        "    on fixed_tick:\n"
        "        reads:\n"
        "            Tile\n"
        "            Floor\n"
        "        effects:\n"
        "            graphics\n");
    INFO(describe(trait));
    REQUIRE(trait.clean());
    CHECK(edges_between(analysis, "WalkLinks", "DrawTiles") == edges_between(trait, "FloorFact", "DrawTiles"));
}

TEST_CASE("Relations: an extern rule may only read relations", "[semantic][relations][contracts]") {
    for (const std::string clause : {"writes", "projects"}) {
        const auto analysis = analyze(
            "extern rule TouchWalk:\n"
            "    each: Tile\n"
            "    on fixed_tick:\n"
            "        " +
            clause +
            ":\n"
            "            Walk\n");
        INFO(clause + "\n" + describe(analysis));
        CHECK(analysis.has("extern rule 'TouchWalk' may only read relations; 'Walk' is under '" + clause + ":'"));
    }
}

// ── Derived relations ───────────────────────────────────────────────────────

namespace {

const std::string kCore =
    "entity Core:\n"
    "    Tile\n";

const std::string kStep =
    "relation Step:\n"
    "    from: Tile\n"
    "    to: Tile\n"
    "    let cost: int = 1\n" +
    kCore;

}  // namespace

TEST_CASE("Derived relations: declarations take the source's end trait", "[semantic][relations][derived]") {
    const auto analysis = analyze(kStep +
                                  "relation Reach = closure(Walk)\n"
                                  "relation Route = shortest(Step, by = cost)\n"
                                  "relation Group = components(Bridge)\n");
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& reach = analysis.program.relations.at("Reach");
    REQUIRE(reach.derivation.has_value());
    CHECK(reach.derivation->kind == DerivationKind::Closure);
    CHECK(reach.derivation->source == relation_id("Walk"));
    CHECK(reach.from.trait.local_name == "Tile");
    CHECK(reach.to.trait.local_name == "Tile");
    CHECK(reach.fields.empty());
    const auto& route = analysis.program.relations.at("Route");
    CHECK(route.derivation->cost_field == "cost");
    REQUIRE(route.fields.size() == 2);
    CHECK(route.find_field("next")->type.kind == TypeKind::EntityId);
    CHECK(route.find_field("distance")->type.kind == TypeKind::Int);
    const auto& group = analysis.program.relations.at("Group");
    CHECK(group.from.one);
    CHECK_FALSE(group.to.one);
}

TEST_CASE("Derived relations: a derived relation may derive from another", "[semantic][relations][derived]") {
    const auto analysis = analyze(
        "relation Group = components(Reach)\n"
        "relation Reach = closure(Walk)\n");
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    CHECK(analysis.program.relations.at("Group").derivation->source == relation_id("Reach"));
    CHECK(analysis.program.relations.at("Group").from.trait.local_name == "Tile");
}

TEST_CASE("Derived relations: declaration errors", "[semantic][relations][derived]") {
    SECTION("unknown source") {
        const auto analysis = analyze("relation Reach = closure(Nope)\n");
        CHECK(analysis.has("unknown relation 'Nope' in `closure(Nope)`"));
    }
    SECTION("ends differ") {
        const auto analysis = analyze("relation Chain = closure(Claim)\n");
        CHECK(analysis.has("`closure` needs one trait on both ends; 'Claim' has `from: Robot` and `to: Task`"));
    }
    SECTION("missing cost field") {
        const auto analysis = analyze(kStep + "relation Route = shortest(Step, by = speed)\n");
        CHECK(analysis.has("relation 'Step' has no field 'speed' for `by`"));
    }
    SECTION("float cost field") {
        const auto analysis = analyze("relation Route = shortest(Walk, by = cost)\n");
        CHECK(analysis.has("`by` needs an `int` field; 'Walk.cost' is 'float'; scale costs to integers"));
    }
    SECTION("derived from itself") {
        const auto analysis = analyze(
            "relation Left = closure(Right)\n"
            "relation Right = closure(Left)\n");
        CHECK(analysis.has("relation 'Left' is derived from itself"));
    }
    SECTION("keep of a derived relation") {
        const auto analysis = analyze("relation Reach = closure(Walk)\n"
                                      "rule ReachLinks:\n" +
                                      kTilePairs +
                                      "    group: links\n"
                                      "    keep Reach(a, b)\n");
        CHECK(analysis.has("'Reach' is derived from 'Walk' and is read-only"));
    }
    SECTION("add and remove of a derived relation") {
        const auto analysis = analyze("relation Reach = closure(Walk)\n"
                                      "rule Adder:\n" +
                                      kTilePairs +
                                      "    on fixed_tick:\n"
                                      "        add Reach(a, b)\n"
                                      "        remove Reach(a, _)\n");
        CHECK(std::ranges::count_if(analysis.diagnostics, [](const Diagnostic& d) {
                  return d.message.contains("'Reach' is derived from 'Walk' and is read-only");
              }) == 2);
    }
}

TEST_CASE("Derived relations: closure and shortest row bindings fix an end", "[semantic][relations][derived]") {
    const std::string relations = kStep +
                                  "relation Reach = closure(Walk)\n"
                                  "relation Route = shortest(Step, by = cost)\n"
                                  "relation Group = components(Walk)\n";
    const auto follow = [&](const std::string& relation, const std::string& where) {
        return analyze(relations + "rule Follow:\n" +
                       "    pairs:\n"
                       "        t: Tile\n"
                       "        r: " +
                       relation + "\n" + where +
                       "    on fixed_tick:\n"
                       "        emit Done to t\n");
    };
    SECTION("closure without an end equality") {
        const auto analysis = follow("Reach", "");
        CHECK(analysis.has("row binding 'r' of derived relation 'Reach' lists every pair; fix one end with "
                           "`r.from == ...` or `r.to == ...` in `where:`"));
    }
    SECTION("an inequality fixes nothing") {
        const auto analysis = follow("Route",
                                     "    where:\n"
                                     "        r.from != t\n");
        CHECK(analysis.has("row binding 'r' of derived relation 'Route' lists every pair"));
    }
    SECTION("from fixed") {
        const auto analysis = follow("Reach",
                                     "    where:\n"
                                     "        r.from == t\n");
        INFO(describe(analysis));
        CHECK(analysis.clean());
    }
    SECTION("to fixed") {
        const auto analysis = follow("Route",
                                     "    where:\n"
                                     "        t == r.to\n"
                                     "        r.distance > 0\n");
        INFO(describe(analysis));
        CHECK(analysis.clean());
    }
    SECTION("components need no end") {
        const auto analysis = follow("Group", "");
        INFO(describe(analysis));
        CHECK(analysis.clean());
    }
    SECTION("unary row domain") {
        const auto unfixed = analyze(relations +
                                     "rule Spread:\n"
                                     "    each: Reach as r\n"
                                     "    on fixed_tick:\n"
                                     "        emit Done to r.to\n");
        CHECK(unfixed.has("row binding 'r' of derived relation 'Reach' lists every pair"));
        const auto fixed = analyze(relations +
                                   "rule Spread:\n"
                                   "    each: Reach as r\n"
                                   "    where:\n"
                                   "        r.from == Core\n"
                                   "    on fixed_tick:\n"
                                   "        emit Done to r.to\n");
        INFO(describe(fixed));
        CHECK(fixed.clean());
    }
    SECTION("tests need no end") {
        const auto analysis = analyze(relations + "rule Probe:\n" + kTilePairs +
                                      "    where:\n"
                                      "        Reach(a, b) or Route(a, _)\n"
                                      "    on fixed_tick:\n"
                                      "        emit Done to a\n");
        INFO(describe(analysis));
        CHECK(analysis.clean());
    }
}

TEST_CASE("Derived relations: keep loops pass through derived relations", "[semantic][relations][derived][rule-keep]") {
    SECTION("a keeper reads the closure of its own relation") {
        const auto analysis = analyze("relation Reach = closure(Walk)\n" +
                                      walk_keeper("        not Reach(a, b)\n"
                                                  "    keep Walk(a, b)\n"));
        CHECK(analysis.has("keep rule 'WalkLinks' reads its own kept relation 'Walk'"));
    }
    SECTION("a loop through a closure") {
        const auto analysis = analyze("relation Reach = closure(Walk)\n"
                                      "rule WalkLinks:\n"
                                      "    pairs:\n"
                                      "        a:\n"
                                      "            Tile\n"
                                      "            Floor\n"
                                      "        b: Tile\n"
                                      "    group: links\n"
                                      "    keep Walk(a, b)\n"
                                      "rule FloorFact:\n"
                                      "    each: Tile\n"
                                      "    group: links\n"
                                      "    where:\n"
                                      "        Reach(self, _)\n"
                                      "    keep Floor\n");
        CHECK(analysis.has("keep rules form a loop through their kept traits and relations"));
    }
    SECTION("a chain through a closure orders the keepers") {
        const auto analysis = analyze("relation Reach = closure(Walk)\n" + kCore + walk_keeper("    keep Walk(a, b)\n") +
                                      "rule ConnectedFact:\n"
                                      "    each: Tile\n"
                                      "    group: links\n"
                                      "    where:\n"
                                      "        Reach(Core, self) or self == Core\n"
                                      "    keep Connected\n");
        INFO(describe(analysis));
        REQUIRE(analysis.clean());
        CHECK(analysis.contract("ConnectedFact").reads.contains(relation_id("Walk")));
        const auto& rounds = analysis.program.execution_graph.keep_rounds;
        REQUIRE(rounds.size() == 1);
        CHECK(rounds[0].depth == 1);
        REQUIRE(rounds[0].handlers.size() == 1);
        CHECK(rounds[0].handlers[0].rule.local_name == "ConnectedFact");
    }
}

TEST_CASE("Derived relations: reads are reads of the source", "[semantic][relations][derived][contracts]") {
    SECTION("closure test") {
        const auto analysis = analyze("relation Reach = closure(Walk)\n"
                                      "rule Probe:\n" +
                                      kTilePairs +
                                      "    where:\n"
                                      "        Reach(a, b)\n"
                                      "    on fixed_tick:\n"
                                      "        emit Done to a\n");
        INFO(describe(analysis));
        CHECK(analysis.contract("Probe").reads.contains(relation_id("Walk")));
    }
    SECTION("shortest row binding") {
        const auto analysis = analyze(kStep +
                                      "relation Route = shortest(Step, by = cost)\n"
                                      "rule Follow:\n"
                                      "    pairs:\n"
                                      "        t: Tile\n"
                                      "        r: Route\n"
                                      "    where:\n"
                                      "        r.to == t\n"
                                      "    on fixed_tick:\n"
                                      "        emit Done to r.next\n");
        INFO(describe(analysis));
        const auto& contract = analysis.contract("Follow");
        CHECK(contract.reads.contains(relation_id("Step")));
        REQUIRE(contract.read_fields.contains(relation_id("Step")));
        CHECK(contract.read_fields.at(relation_id("Step")).fields.contains("cost"));
    }
    SECTION("through two derivations") {
        const auto analysis = analyze("relation Reach = closure(Walk)\n"
                                      "relation Group = components(Reach)\n"
                                      "rule Probe:\n" +
                                      kTilePairs +
                                      "    where:\n"
                                      "        Group(a, b)\n"
                                      "    on fixed_tick:\n"
                                      "        emit Done to a\n");
        const auto& contract = analysis.contract("Probe");
        CHECK(contract.reads.contains(relation_id("Reach")));
        CHECK(contract.reads.contains(relation_id("Walk")));
    }
}

namespace {

std::string row_join(const std::string& first,
                     const std::string& second,
                     const std::string& predicate,
                     const std::string& name    = "Joined",
                     const std::string& clauses = "",
                     const std::string& body    = "emit Done to a.from") {
    return "rule " + name + ":\n    pairs:\n        a: " + first + "\n        b: " + second + "\n    where:\n        " +
           predicate + "\n" + clauses + "    on fixed_tick:\n        " + body + "\n";
}

}  // namespace

TEST_CASE("Relations: endpoint joins accept two row roles", "[semantic][relations][row-join]") {
    for (const std::string first : {"from", "to"}) {
        for (const std::string second : {"from", "to"}) {
            const auto equality = "a." + first + " == b." + second;
            for (const std::string right : {"Walk", "Bridge"}) {
                const auto analysis = analyze(row_join("Walk", right, "(" + equality + " and a.from != Boss)"));
                INFO(describe(analysis));
                CHECK(analysis.clean());
                CHECK(find_row_end_join(analysis.rule("Joined")).has_value());
            }
            const auto reversed = analyze(row_join("Bridge", "Walk", "b." + second + " == a." + first));
            INFO(describe(reversed));
            CHECK(reversed.clean());
        }
    }
}

TEST_CASE("Relations: imported row joins keep canonical identities", "[semantic][relations][row-join]") {
    const auto analysis = analyze_with_library(hidden_library(), row_join("lib.Hidden", "lib.Owner", "a.to == b.to"));
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& bindings = analysis.contract("Joined").pair_bindings;
    REQUIRE(bindings.size() == 2);
    CHECK(bindings[0].relation == make_symbol_id(SymbolKind::Relation, "lib", "Hidden"));
    CHECK(bindings[1].relation == make_symbol_id(SymbolKind::Relation, "lib", "Owner"));
}

TEST_CASE("Relations: row joins require endpoint equality", "[semantic][relations][row-join]") {
    for (const std::string predicate :
         {"a.cost == b.cost", "a.to == b.from or a.from == b.to", "not (a.to == b.from)", "a.from == a.to"}) {
        const auto analysis = analyze(row_join("Walk", "Walk", predicate));
        INFO(describe(analysis));
        CHECK(analysis.has("top-level endpoint equality"));
    }
}

TEST_CASE("Relations: derived row joins need an available anchor", "[semantic][relations][row-join]") {
    const std::string declarations = "relation Reach = closure(Walk)\nrelation Group = components(Walk)\n";
    for (const std::string source : {"Walk", "Group"}) {
        const auto analysis = analyze(declarations + row_join(source, "Reach", "a.to == b.from"));
        INFO(describe(analysis));
        CHECK(analysis.clean());
        const auto reverse = analyze(declarations + row_join("Reach", source, "a.to == b.from"));
        INFO(describe(reverse));
        CHECK(reverse.clean());
    }
    const auto anchored = analyze(declarations + row_join("Reach", "Reach", "(a.from == Boss and a.to == b.from)"));
    INFO(describe(anchored));
    CHECK(anchored.clean());
    const auto circular = analyze(declarations + row_join("Reach", "Reach", "a.to == b.from"));
    INFO(describe(circular));
    CHECK(circular.has("unanchored"));
}

TEST_CASE("Relations: bad row joins do not hide later errors", "[semantic][relations][row-join]") {
    const auto analysis =
        analyze(row_join("Walk", "Walk", "a.cost == b.cost") + row_join("Walk", "Bridge", "a.from != b.to", "Later"));
    INFO(describe(analysis));
    CHECK(analysis.has("top-level endpoint equality"));
    CHECK(std::ranges::count_if(analysis.diagnostics, [](const Diagnostic& diagnostic) {
              return diagnostic.level == DiagnosticLevel::Error;
          }) >= 2);
}

TEST_CASE("Relations: joined contracts read both roles and derived sources",
          "[semantic][relations][row-join][contracts]") {
    const auto stored = analyze(row_join("Walk", "Bridge", "a.to == b.from"));
    INFO(describe(stored));
    REQUIRE(stored.clean());
    const auto& direct = stored.contract("Joined");
    REQUIRE(direct.pair_bindings.size() == 2);
    CHECK(direct.pair_bindings[0].name == "a");
    CHECK(direct.pair_bindings[1].name == "b");
    CHECK(direct.reads.contains(relation_id("Walk")));
    CHECK(direct.reads.contains(relation_id("Bridge")));
    const auto paths =
        analyze(kStep + "relation Route = shortest(Step, by = cost)\n" + row_join("Walk", "Route", "a.to == b.from"));
    INFO(describe(paths));
    REQUIRE(paths.clean());
    const auto& derived = paths.contract("Joined");
    CHECK(derived.reads.contains(relation_id("Walk")));
    CHECK(derived.reads.contains(relation_id("Route")));
    CHECK(derived.reads.contains(relation_id("Step")));
    REQUIRE(derived.read_fields.contains(relation_id("Step")));
    CHECK(derived.read_fields.at(relation_id("Step")).fields.contains("cost"));
    const auto kept = analyze(walk_keeper("    keep Walk(a, b)\n") + "relation Reach = closure(Walk)\n" +
                              row_join("Bridge", "Reach", "a.to == b.from"));
    INFO(describe(kept));
    REQUIRE(kept.clean());
    CHECK(kept.contract("Joined").reads.contains(relation_id("Walk")));
    const auto same = analyze(row_join("Walk", "Walk", "a.to == b.from\n        a.cost > 0.0\n        b.cost > 0.0\n        true"));
    INFO(describe(same));
    REQUIRE(same.clean());
    const auto& same_contract = same.contract("Joined");
    CHECK(same_contract.pair_bindings[0].relation == same_contract.pair_bindings[1].relation);
    CHECK(same_contract.staging.where == std::vector{ClauseStage::Row, ClauseStage::BindingLeft,
                                                   ClauseStage::BindingRight, ClauseStage::Activation});
}

TEST_CASE("Relations: row joins retain row restrictions", "[semantic][relations][row-join]") {
    const auto check = [](const std::string& clauses, const std::string& body, const std::string& message) {
        CAPTURE(clauses, body);
        const auto analysis = analyze(row_join("Walk", "Walk", "a.to == b.from", "Joined", clauses, body));
        INFO(describe(analysis));
        CHECK(analysis.has(message));
    };
    check("", "a.cost = 2.0", "relation rows are read-only");
    check("", "destroy a", "is a relation row, not an entity");
    check("", "emit Done to self", "`self` is unavailable");
    check("", "let x = a.from[Robot].x", "which carries 'Tile'");
    check("", "add Claim(a.from, b.to)", "is `one`");
    check("    limit: 1 per a\n", "emit Done", "names a relation row");
    check("    reduce:\n        n = count()\n", "emit Done", "`reduce:` can't run over relation rows");
    check("    keep Floor on a\n", "emit Done", "`keep` can't run over relation rows");
    auto limited_source =
        row_join("Walk", "Bridge", "a.to == b.from", "Joined", "    limit: 2\n", "remove Walk(a.from, b.to)");
    limited_source.insert(limited_source.find("    where:"), "    order by:\n        a.cost asc\n");
    const auto limited = analyze(limited_source);
    INFO(describe(limited));
    CHECK(limited.clean());
    auto lifecycle_source = row_join("Walk", "Bridge", "a.to == b.from");
    lifecycle_source.replace(lifecycle_source.find("on fixed_tick"), std::string("on fixed_tick").size(), "on added Tile");
    CHECK(analyze(lifecycle_source).has("lifecycle triggers are not allowed in pair rules"));
    auto excluded_source = row_join("Walk", "Bridge", "a.to == b.from");
    excluded_source.insert(excluded_source.find("    where:"), "    without: Floor\n");
    ErrorReporter errors;
    Lexer lexer("module game\n" + kPrelude + excluded_source, "game.cactus", errors);
    Parser parser(lexer.tokenize(), errors);
    (void)parser.parse_program();
    CHECK(errors.has_errors());
    CHECK(std::ranges::any_of(errors.diagnostics(), [](const Diagnostic& diagnostic) {
        return diagnostic.message.contains("cannot be combined with 'pairs:'");
    }));
}

TEST_CASE("Relations: joined reads participate in descendant occurrence conflicts",
          "[semantic][relations][row-join][contracts]") {
    auto joined = row_join("Walk", "Bridge", "a.to == b.from", "Joined", "", "remove Bridge(a.from, b.to)");
    joined.replace(joined.find("on fixed_tick"), std::string("on fixed_tick").size(), "on ReadRows");
    const auto producers =
        "event ReadRows\nevent ChangeRows\n"
        "rule RequestRead:\n    on fixed_tick:\n        emit ReadRows\n"
        "rule RequestChange:\n    on fixed_tick:\n        emit ChangeRows\n";
    const auto writer =
        "rule Change:\n    each: Bridge as row\n    on ChangeRows:\n        add Bridge(row.from, row.to)\n";
    const auto unordered = analyze(producers + joined + writer);
    INFO(describe(unordered));
    CHECK(unordered.has("unorientable conflict"));
    CHECK(unordered.has("game.Bridge"));
    auto ordered_producers = std::string(producers);
    ordered_producers.insert(ordered_producers.find("    on fixed_tick:"), "    after:\n        RequestChange\n");
    const auto ordered = analyze(ordered_producers + joined + writer);
    INFO(describe(ordered));
    CHECK(ordered.clean());
}

namespace {

bool reads_field(const HandlerContract& contract, const std::string& trait, const std::string& field) {
    const auto found = std::ranges::find_if(contract.read_fields,
                                            [&](const auto& entry) { return entry.first.local_name == trait; });
    return found != contract.read_fields.end() && (found->second.all || found->second.fields.contains(field));
}

bool binds_read(const HandlerContract& contract, const std::string& trait) {
    return std::ranges::any_of(contract.bound_reads,
                               [&](const BoundTraitAccess& access) { return access.trait.local_name == trait; });
}

}  // namespace

TEST_CASE("Relations: a pair rule reads the end traits of a row", "[semantic][relations][end-reads]") {
    const auto analysis = analyze(
        "rule Chase:\n"
        "    pairs:\n"
        "        robot: Robot\n"
        "        s: Seen\n"
        "    order by:\n"
        "        s.to[Task].x asc\n"
        "    where:\n"
        "        s.from == robot\n"
        "        s.to[Task].x > robot[Robot].x\n"
        "    on fixed_tick:\n"
        "        if s.from[Robot].busy:\n"
        "            emit Done to s.from\n");
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& contract = analysis.contract("Chase");
    CHECK(reads_field(contract, "Task", "x"));
    CHECK(reads_field(contract, "Robot", "busy"));
    CHECK_FALSE(binds_read(contract, "Task"));
    CHECK_FALSE(contract.own_row_traits.contains(make_symbol_id(SymbolKind::Trait, "game", "Task")));
}

TEST_CASE("Relations: a unary row domain reads the end traits of its row", "[semantic][relations][end-reads]") {
    const auto analysis = analyze(
        "rule Pick:\n"
        "    each: Seen as s\n"
        "    order by:\n"
        "        s.to[Task].x asc\n"
        "    where:\n"
        "        s.from[Robot].x > s.to[Task].x\n"
        "    on fixed_tick:\n"
        "        if not s.to[Task].taken:\n"
        "            emit Done to s.from\n");
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    const auto& contract = analysis.contract("Pick");
    CHECK(reads_field(contract, "Robot", "x"));
    CHECK(reads_field(contract, "Task", "x"));
    CHECK(reads_field(contract, "Task", "taken"));
    CHECK_FALSE(contract.own_row_traits.contains(make_symbol_id(SymbolKind::Trait, "game", "Robot")));
}

TEST_CASE("Relations: an unjoined pair compares a row end with the other binding",
          "[semantic][relations][end-reads]") {
    const auto analysis = analyze(
        "rule Use:\n"
        "    pairs:\n"
        "        s: Seen\n"
        "        tile: Tile\n"
        "    where:\n"
        "        s.from[Robot].x > tile[Tile].height\n"
        "    on fixed_tick:\n"
        "        emit Done to s.from\n");
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    CHECK(reads_field(analysis.contract("Use"), "Robot", "x"));
}

TEST_CASE("Relations: a derived row reads its end trait", "[semantic][relations][end-reads][derived]") {
    const auto analysis = analyze(kStep +
                                  "relation Route = shortest(Step, by = cost)\n"
                                  "rule Follow:\n"
                                  "    pairs:\n"
                                  "        t: Tile\n"
                                  "        route: Route\n"
                                  "    where:\n"
                                  "        route.from == t\n"
                                  "        route.to[Tile].x > 0\n"
                                  "    on fixed_tick:\n"
                                  "        emit Done to t\n");
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    CHECK(reads_field(analysis.contract("Follow"), "Tile", "x"));
}

TEST_CASE("Relations: reads through a row end are limited", "[semantic][relations][end-reads]") {
    SECTION("another trait") {
        const auto analysis = analyze(
            "rule Peek:\n"
            "    each: Seen as s\n"
            "    where:\n"
            "        s.from[Task].x > 0.0\n"
            "    on fixed_tick:\n"
            "        emit Done to s.from\n");
        INFO(describe(analysis));
        CHECK(analysis.has("can't read 'Task' through relation end 's.from', which carries 'Robot'"));
        CHECK(analysis.has("pairs:"));
    }
    SECTION("a write") {
        const auto analysis = analyze(
            "rule Poke:\n"
            "    each: Seen as s\n"
            "    on fixed_tick:\n"
            "        s.to[Task].x = 0.0\n");
        INFO(describe(analysis));
        CHECK(analysis.has("relation end 's.to' is read-only; use 'set Task on s.to:'"));
    }
    SECTION("a compound write in a pair rule") {
        const auto analysis = analyze(
            "rule Poke:\n"
            "    pairs:\n"
            "        robot: Robot\n"
            "        s: Seen\n"
            "    where:\n"
            "        s.from == robot\n"
            "    on fixed_tick:\n"
            "        s.from[Robot].x += 1.0\n");
        INFO(describe(analysis));
        CHECK(analysis.has("relation end 's.from' is read-only"));
    }
}

TEST_CASE("Relations: a writer of an end field and a reader through the end are ordered",
          "[semantic][relations][end-reads][handler-contracts]") {
    const auto analysis = analyze(
        "rule Move:\n"
        "    each: Robot as robot\n"
        "    on fixed_tick:\n"
        "        robot.x += 1.0\n"
        "rule Pick:\n"
        "    each: Seen as s\n"
        "    where:\n"
        "        s.from[Robot].x > 1.0\n"
        "    on fixed_tick:\n"
        "        emit Done to s.from\n");
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    CHECK(edges_between(analysis, "Move", "Pick") > 0);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity,bugprone-unchecked-optional-access)

TEST_CASE("Endpoint limits reject invalid domains and capacities", "[relations][endpoint-limit]") {
    const std::string limits[] = {
        "1 per candidate.from, 2 per candidate.from", "1 per candidate", "1 per missing.from",
        "candidate.from per candidate.to", "1.0 per candidate.to", "true per candidate.from",
        "Boss[Player].missing per candidate.from", "1 per actor.from"
    };
    for (const auto& limit : limits) {
        const auto result = analyze("rule Bad:\n    pairs:\n        candidate: Seen\n        actor: Robot\n"
                                    "    limit: " + limit + "\n    on fixed_tick:\n        emit Done\n");
        INFO(limit);
        INFO(describe(result));
        CHECK_FALSE(result.clean());
    }
}

TEST_CASE("Endpoint uniqueness retains proof restrictions", "[relations][endpoint-limit]") {
    const std::string limits[] = {"1 per candidate.from", "1 per candidate.to",
                                  "2 per candidate.from, 1 per candidate.to"};
    for (const auto& limit : limits) {
        const auto result = analyze("rule Bad:\n    each: Seen as candidate\n"
                                    "    where: not Claim(candidate.from, _) and not Claim(_, candidate.to)\n"
                                    "    limit: " + limit + "\n    on fixed_tick:\n"
                                    "        add Claim(candidate.from, candidate.to)\n");
        INFO(describe(result));
        CHECK(result.has("not limited to one"));
    }
    for (const std::string trigger : {"fixed_tick", "OrderGiven"}) {
        const auto result = analyze("rule Bad:\n    each: Seen as candidate\n"
                                    "    limit: 1 per candidate.from, 1 per candidate.to\n"
                                    "    on " + trigger + ":\n        add Claim(candidate.from, candidate.to)\n");
        INFO(describe(result));
        CHECK_FALSE(result.clean());
    }
}

TEST_CASE("Endpoint limits leave rows and endpoint traits read only", "[relations][endpoint-limit]") {
    for (const std::string body : {"candidate.from[Robot].x = 1.0", "candidate.from = Boss",
                                   "let value = candidate.from[Task].x"}) {
        ErrorReporter errors;
        Lexer lexer("module game\n" + kPrelude + "rule Bad:\n    each: Seen as candidate\n"
                    "    limit: 1 per candidate.from\n    on fixed_tick:\n        " + body + "\n",
                    "game.cactus", errors);
        Parser parser(lexer.tokenize(), errors);
        auto ast = parser.parse_program();
        if (!errors.has_errors()) {
            SemanticAnalyzer analyzer(errors);
            (void)analyzer.analyze(ast);
        }
        INFO(body);
        CHECK(errors.has_errors());
    }
    const auto declared = analyze("rule Read:\n    each: Seen as candidate\n"
                                  "    limit: 1 per candidate.from\n    on fixed_tick:\n"
                                  "        if candidate.from[Robot].x > 0.0:\n            emit Done\n");
    INFO(describe(declared));
    CHECK(declared.clean());
}
TEST_CASE("Endpoint key parser rejects fields and nested paths", "[relations][endpoint-limit]") {
    for (const std::string key : {"candidate.score", "candidate.from.owner"}) {
        ErrorReporter errors;
        Lexer lexer("module game\n" + kPrelude + "rule Bad:\n    each: Seen as candidate\n"
                    "    limit: 1 per " + key + "\n    on fixed_tick:\n        emit Done\n", "game.cactus", errors);
        Parser parser(lexer.tokenize(), errors);
        (void)parser.parse_program();
        CHECK(errors.has_errors());
        CHECK_FALSE(errors.diagnostics().empty());
    }
}

TEST_CASE("Endpoint limits accept named capacities", "[relations][endpoint-limit]") {
    const auto result = analyze("const:\n    SEATS: int = 3\nrule Seats:\n    each: Seen as candidate\n"
                                "    limit: SEATS per candidate.to\n    on fixed_tick:\n        emit Done\n");
    INFO(describe(result));
    CHECK(result.clean());
}

TEST_CASE("Endpoint proofs match exact keys in joined and mixed domains", "[relations][endpoint-limit]") {
    const std::string domains[] = {
        "    each: Seen as candidate\n",
        "    pairs:\n        candidate: Seen\n        actor: Robot\n",
        "    pairs:\n        candidate: Seen\n        witness: Seen\n"
    };
    for (const auto& domain : domains) {
        const auto result = analyze("const:\n    ONE: int = 1\nrule ClaimRows:\n" + domain +
            "    where:\n        not Claim(candidate.from, _)\n        not Claim(_, candidate.to)\n" +
            (domain.contains("witness") ? "        candidate.from == witness.from\n" : "") +
            "    limit: ONE per candidate.from, ONE per candidate.to\n"
            "    on fixed_tick:\n        add Claim(candidate.from, candidate.to)\n");
        INFO(describe(result));
        CHECK(result.clean());
    }
    const auto mismatch = analyze(
        "rule Bad:\n    pairs:\n        candidate: Seen\n        witness: Seen\n"
        "    where:\n        candidate.from == witness.from\n"
        "        not Claim(witness.from, _)\n        not Claim(_, candidate.to)\n"
        "    limit: 1 per candidate.from, 1 per candidate.to\n"
        "    on fixed_tick:\n        add Claim(witness.from, candidate.to)\n");
    CHECK(mismatch.has("not limited to one"));
}

TEST_CASE("Unary row partition rejects unknown bare bindings", "[relations][endpoint-limit]") {
    const auto result = analyze("rule Bad:\n    each: Seen as candidate\n"
                                "    limit: 1 per missing\n    on fixed_tick:\n        emit Done\n");
    CHECK_FALSE(result.clean());
}

TEST_CASE("Constant expression capacities prove one with total integer arithmetic", "[relations][endpoint-limit]") {
    for (const std::string count : {"2 - 1", "CHAIN", "(2147483647 + 1) - 2147483647",
                                   "(-3 / 2) + 3", "(5 / 0) + 1", "5 % 0 - 4"}) {
        const auto result = analyze("const:\n    ONE: int = 2 - 1\n    CHAIN: int = ONE * 1\n"
            "rule ClaimRows:\n    each: Seen as candidate\n"
            "    where: not Claim(candidate.from, _) and not Claim(_, candidate.to)\n"
            "    limit: " + count + " per candidate.from, 1 per candidate.to\n"
            "    on fixed_tick:\n        add Claim(candidate.from, candidate.to)\n");
        INFO(count);
        INFO(describe(result));
        CHECK(result.clean());
    }
}

TEST_CASE("Endpoint proofs handle reversed and one-sided relations", "[relations][endpoint-limit]") {
    for (const bool reversed : {false, true}) {
        for (const bool to_one : {false, true}) {
            const auto from = reversed ? "candidate.to" : "candidate.from";
            const auto to = reversed ? "candidate.from" : "candidate.to";
            const auto result = analyze("relation Award:\n    from: " + std::string(reversed ? "Task" : "Robot") +
                " one\n    to: " + (reversed ? "Robot" : "Task") + (to_one ? " one\n" : "\n") +
                "rule AwardRows:\n    each: Seen as candidate\n"
                "    where: not Award(" + from + ", _) and not Award(_, " + to + ")\n"
                "    limit: 1 per candidate.from, 1 per candidate.to\n"
                "    on fixed_tick:\n        add Award(" + from + ", " + to + ")\n");
            INFO(describe(result));
            CHECK(result.clean());
        }
    }
    const auto mixed = analyze("rule Mixed:\n    pairs:\n        actor: Robot\n        candidate: Seen\n"
        "    where:\n        actor == candidate.from\n        not Claim(actor, _)\n        not Claim(_, candidate.to)\n"
        "    limit: 1 per actor, 1 per candidate.to\n"
        "    on fixed_tick:\n        add Claim(actor, candidate.to)\n");
    INFO(describe(mixed));
    CHECK(mixed.clean());
}

TEST_CASE("Endpoint proofs retain free tests and single-adder checks", "[relations][endpoint-limit]") {
    const std::string header = "    each: Seen as candidate\n"
        "    where: not Claim(candidate.from, _) and not Claim(_, candidate.to)\n"
        "    limit: 1 per candidate.from, 1 per candidate.to\n"
        "    on fixed_tick:\n        add Claim(candidate.from, candidate.to)\n";
    const auto duplicate = analyze("rule First:\n" + header + "rule Second:\n" + header);
    CHECK_FALSE(duplicate.clean());
    const auto nested = analyze("rule Bad:\n    each: Seen as candidate\n"
        "    where: (not Claim(candidate.from, _) or true) and not Claim(_, candidate.to)\n"
        "    limit: 1 per candidate.from, 1 per candidate.to\n"
        "    on fixed_tick:\n        add Claim(candidate.from, candidate.to)\n");
    CHECK(nested.has("lacks"));
    const auto dynamic = analyze("rule Bad:\n    each: Claim as candidate\n"
        "    limit: candidate.score per candidate.from\n    on fixed_tick:\n        emit Done\n");
    CHECK(dynamic.has("only constants"));
    const auto impure = analyze("extern func roll() int\nrule Bad:\n    each: Seen as candidate\n"
        "    limit: roll() per candidate.from\n    on fixed_tick:\n        emit Done\n");
    CHECK_FALSE(impure.clean());
    const auto errors = analyze("rule Bad:\n    each: Seen as candidate\n"
        "    limit: true per candidate.from, 1.5 per candidate.to\n    on fixed_tick:\n        emit Done\n");
    CHECK(std::ranges::count_if(errors.diagnostics, [](const Diagnostic& diagnostic) {
        return diagnostic.level == DiagnosticLevel::Error;
    }) >= 2);
}

TEST_CASE("Endpoint key syntax rejects nesting and more than two parts", "[relations][endpoint-limit]") {
    for (const std::string suffix : {"candidate.from.owner", "candidate.from, 1 per candidate.to, 1 per candidate.from"}) {
        ErrorReporter errors;
        Lexer lexer("module game\n" + kPrelude + "rule Bad:\n    each: Seen as candidate\n"
                    "    limit: 1 per " + suffix + "\n    on fixed_tick:\n        emit Done\n", "game.cactus", errors);
        Parser parser(lexer.tokenize(), errors);
        (void)parser.parse_program();
        CHECK(std::ranges::any_of(errors.diagnostics(), [](const Diagnostic& diagnostic) {
            return diagnostic.message.contains("partition") || diagnostic.message.contains("endpoint key");
        }));
    }
}

TEST_CASE("Endpoint key errors retain independent capacity diagnostics", "[relations][endpoint-limit]") {
    const auto result = analyze("rule Bad:\n    pairs:\n        actor: Robot\n        candidate: Seen\n"
        "    limit: 1 per actor.from, true per candidate.to\n"
        "    on fixed_tick:\n        emit Done\n");
    CHECK(result.has("must name a relation row binding"));
    CHECK(result.has("must be of type 'int'"));
}

TEST_CASE("Relation keeps project direct row keys", "[relations][row-projection]") {
    for (const auto& keys : {"edge.from, edge.to", "edge.to, edge.from", "edge.from, edge.from"}) {
        const auto result = analyze(
            std::string("rule Project:\n    each: Walk as edge\n    group: links\n    keep Bridge(") + keys + ")\n");
        INFO(describe(result));
        CHECK(result.clean());
    }
    for (const auto& domain : {"    pairs:\n        tile: Tile\n        edge: Walk\n    group: links\n    where: tile "
                               "== edge.from\n    keep Bridge(tile, edge.to)\n",
                               "    pairs:\n        edge: Walk\n        other: Walk\n    group: links\n    where: "
                               "edge.to == other.from\n    keep Bridge(edge.from, other.to)\n"}) {
        const auto result = analyze(std::string("rule Project:\n") + domain);
        INFO(describe(result));
        CHECK(result.clean());
    }
}

TEST_CASE("Projected keep payloads are uniform", "[relations][row-projection]") {
    for (const auto& expression : {"1.0", "2.0 + 3.0"}) {
        const auto result = analyze(std::string("rule Project:\n    each: Bridge as edge\n    group: links\n    keep "
                                                "Walk(edge.to, edge.from):\n        cost = ") +
                                    expression + "\n");
        INFO(describe(result));
        CHECK(result.clean());
    }
    const auto result = analyze(
        "rule Project:\n    each: Walk as edge\n    group: links\n    keep Bridge(edge.to, edge.from):\n        cost = "
        "edge.cost\n");
    CHECK(result.has("independent of domain bindings"));
}

TEST_CASE("Projected keeps retain definition restrictions", "[relations][row-projection]") {
    for (const auto& suffix : {"    keep Bridge(edge.from, edge.to)\n    on fixed_tick:\n        emit Done\n",
                               "    keep Bridge(edge.from, edge.to)\n    limit: 1\n",
                               "    keep Bridge(edge.from, edge.to) if true\n",
                               "    keep Bridge(edge.from, edge.to) on edge\n",
                               "    keep Floor\n"}) {
        INFO(suffix);
        const auto result = analyze(std::string("rule Project:\n    each: Walk as edge\n    group: links\n") + suffix);
        CHECK_FALSE(result.clean());
    }
    const auto ungrouped = analyze("rule Project:\n    each: Walk as edge\n    keep Bridge(edge.from, edge.to)\n");
    CHECK(ungrouped.has("group"));
    const auto cycle =
        analyze("rule Project:\n    each: Walk as edge\n    group: links\n    keep Walk(edge.to, edge.from)\n");
    CHECK_FALSE(cycle.clean());
    const auto ordered = analyze(
        "rule Project:\n    each: Walk as edge\n    order by: edge.cost asc\n    group: links\n    keep "
        "Bridge(edge.from, edge.to)\n");
    CHECK(ordered.has("order by:"));
}

TEST_CASE("Projected keep keys must identify compatible endpoints", "[relations][row-projection]") {
    for (const auto& key : {"missing.from", "edge.cost", "edge", "edge.from.x"}) {
        ErrorReporter errors;
        Lexer lexer("module game\n" + kPrelude +
                        std::string("rule Project:\n    each: Walk as edge\n    group: links\n    keep Bridge(") + key +
                        ", edge.to)\n",
                    "game.cactus",
                    errors);
        Parser parser(lexer.tokenize(), errors);
        auto ast = parser.parse_program();
        if (!errors.has_errors()) {
            SemanticAnalyzer analyzer(errors);
            (void)analyzer.analyze(ast);
        }
        CHECK(errors.has_errors());
    }
    const auto result =
        analyze("rule Project:\n    each: Walk as edge\n    group: links\n    keep Owns(edge.from, edge.to)\n");
    CHECK(result.has("Player"));
}

TEST_CASE("Projected payload scope accepts named fields and rejects witnesses", "[relations][row-projection]") {
    const std::string setup =
        "entity Origin:\n    Tile\n"
        "relation Output:\n    from: Tile\n    to: Tile\n    let cost: float\n"
        "func identity(value: float) float:\n    return value\n"
        "const:\n    COST = 4.0\n";
    const std::string keeper =
        "rule Project:\n    each: Walk as edge\n    group: links\n    keep Output(edge.from, edge.to)";
    for (const auto& value : {"Origin[Tile].height", "identity(1.0)", "COST"}) {
        const auto result = analyze(setup + keeper + ":\n        cost = " + value + "\n");
        INFO(describe(result));
        CHECK(result.clean());
    }
    for (const auto& value : {"edge.cost", "identity(edge.cost)"}) {
        const auto result = analyze(setup + keeper + ":\n        cost = " + value + "\n");
        CHECK(result.has("independent of domain bindings"));
    }
    CHECK(analyze(setup + keeper + "\n").has("required field 'cost'"));
    CHECK(analyze(setup + "extern func roll() float\n" + keeper + ":\n        cost = roll()\n").has("pure"));
    const auto mixed =
        analyze(setup +
                "rule Project:\n    pairs:\n        tile: Tile as t\n        edge: Walk\n    group: links\n    where: "
                "tile == edge.from\n    keep Output(tile, edge.to):\n        cost = t.height\n");
    CHECK(mixed.has("independent of domain bindings"));
}

TEST_CASE("Projected keep dependencies and source bounds remain checked", "[relations][row-projection]") {
    const std::string origin = "entity Origin:\n    Tile\n";
    const std::string keeper =
        "rule Project:\n    each: Walk as edge\n    group: links\n    keep Bridge(edge.from, edge.to)\n";
    CHECK_FALSE(
        analyze(keeper + "rule Other:\n    each: Walk as edge\n    group: links\n    keep Bridge(edge.to, edge.from)\n")
            .clean());
    CHECK_FALSE(analyze(keeper + "rule Write:\n    on fixed_tick:\n        add Bridge(Boss, Boss)\n").clean());
    CHECK_FALSE(analyze("relation Single:\n    from: Tile one\n    to: Tile\nrule Project:\n    each: Walk as edge\n   "
                        " group: links\n    keep Single(edge.from, edge.to)\n")
                    .clean());
    const auto unbounded = analyze(
        "relation Reach = closure(Walk)\nrule Project:\n    each: Reach as edge\n    group: links\n    keep "
        "Bridge(edge.from, edge.to)\n");
    CHECK_FALSE(unbounded.clean());
    const auto bounded = analyze(origin +
                                 "relation Reach = closure(Walk)\nrule Project:\n    each: Reach as edge\n    group: "
                                 "links\n    where: edge.from == Origin\n    keep Bridge(edge.from, edge.to)\n");
    INFO(describe(bounded));
    CHECK(bounded.clean());
    const auto cycle = analyze(origin +
                               "relation Reach = closure(Bridge)\nrule Project:\n    each: Reach as edge\n    group: "
                               "links\n    where: edge.from == Origin\n    keep Bridge(edge.from, edge.to)\n");
    CHECK(cycle.has("reads its own kept relation"));
    const auto transitive =
        analyze(keeper + "rule Back:\n    each: Bridge as edge\n    group: links\n    keep Walk(edge.from, edge.to)\n");
    CHECK(transitive.has("keep rules form a loop"));
}

TEST_CASE("Projected keeps can target imported relations", "[relations][row-projection]") {
    const std::string source = "relation Source:\n    from: lib.Thing\n    to: lib.Port\n";
    const std::string keeper =
        "rule Project:\n    each: Source as edge\n    group: links\n    keep lib.Hidden(edge.from, edge.to)\n";
    CHECK(analyze_with_library(hidden_library(), source + keeper).clean());
    auto kept                           = hidden_library();
    kept.relations.at("Hidden").kept_by = "Existing";
    CHECK_FALSE(analyze_with_library(kept, source + keeper).clean());
}
