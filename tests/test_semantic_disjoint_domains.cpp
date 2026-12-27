// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "common/error_reporter.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/program_linker.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace cactus;

namespace {

const std::string kPrelude =
    "module game\n"
    "extern event frame:\n"
    "    dt: float\n"
    "phase tick:\n"
    "    from:\n"
    "        frame\n"
    "trait Health:\n"
    "    var hp: int = 0\n"
    "    var team: int = 0\n"
    "trait Hero\n"
    "trait Enemy\n"
    "entity Knight:\n"
    "    Hero\n"
    "    Health\n"
    "entity Orc:\n"
    "    Enemy\n"
    "    Health\n";

const std::string kHealHero =
    "rule HealHero:\n"
    "    each:\n"
    "        Hero\n"
    "        Health as h\n"
    "    on tick:\n"
    "        h.hp = 10\n";

const std::string kHurtEnemy =
    "rule HurtEnemy:\n"
    "    each:\n"
    "        Enemy\n"
    "        Health as h\n"
    "    on tick:\n"
    "        h.hp = 1\n";

struct Analysis {
    std::unique_ptr<ProgramNode> ast;
    DecoratedProgram program;
    std::vector<Diagnostic> diagnostics;

    [[nodiscard]] std::vector<std::string> errors() const {
        std::vector<std::string> messages;
        for (const auto& diagnostic : diagnostics) {
            if (diagnostic.level == DiagnosticLevel::Error) {
                messages.push_back(diagnostic.message);
            }
        }
        return messages;
    }
    [[nodiscard]] bool clean() const {
        return errors().empty();
    }
    [[nodiscard]] bool unorientable(const std::string& first, const std::string& second) const {
        const auto prefix = "unorientable conflict between 'game." + first + "/on game.tick' and 'game." + second +
                            "/on game.tick'";
        return std::ranges::any_of(errors(), [&](const std::string& message) { return message.starts_with(prefix); });
    }
    [[nodiscard]] bool has_edge(const std::string& first, const std::string& second) const {
        return std::ranges::any_of(program.execution_graph.schedule_edges, [&](const ScheduleEdge& edge) {
            const auto& before = edge.before.rule.local_name;
            const auto& after  = edge.after.rule.local_name;
            return (before == first && after == second) || (before == second && after == first);
        });
    }
    [[nodiscard]] std::optional<std::uint64_t> level(const std::string& rule) const {
        for (const auto& entry : program.execution_graph.dependency_levels) {
            if (std::ranges::contains(entry.handlers, rule, [](const HandlerIdentity& id) { return id.rule.local_name; })) {
                return entry.index;
            }
        }
        return std::nullopt;
    }
};

std::string describe(const Analysis& analysis) {
    std::string text;
    for (const auto& d : analysis.diagnostics) {
        text += std::to_string(d.location.line) + ":" + std::to_string(d.location.column) + ": " + d.message + "\n";
    }
    return text;
}

// Analyzes the prelude plus `body`, then runs the whole-program passes when analysis is clean.
Analysis analyze(const std::string& body) {
    Analysis analysis;
    ErrorReporter errors;
    Lexer lexer(kPrelude + body, "game.cactus", errors);
    Parser parser(lexer.tokenize(), errors);
    analysis.ast = std::make_unique<ProgramNode>(parser.parse_program());
    REQUIRE_FALSE(errors.has_errors());
    SemanticAnalyzer analyzer(errors);
    analysis.program = analyzer.analyze(*analysis.ast);
    if (!errors.has_errors()) {
        run_whole_program_passes(analysis.program, errors);
    }
    analysis.diagnostics = errors.diagnostics();
    return analysis;
}

const std::string kParent = "trait Parent:\n    let parent: entity_id\n";

}  // namespace

TEST_CASE("Hierarchy commands compare all recipients", "[hierarchy-order]") {
    const std::string erase  = "rule Delete:\n    on tick:\n        destroy Knight\n";
    const std::string detach = "rule Detach:\n    on tick:\n        remove Parent from Orc\n";
    const auto conflict      = [&](const std::string& rules) {
        const auto result  = analyze(kParent + rules);
        const auto message = describe(result);
        INFO(message);
        CHECK(result.unorientable("Delete", "Detach"));
        for (const auto* part : {"game.Parent", "destroy", "remove", "after: Delete", "after: Detach"}) {
            CHECK(message.contains(part));
        }
    };
    conflict(erase + detach);
    conflict(detach + erase);
    conflict(erase + "rule Detach:\n    on tick:\n        remove Parent from Knight\n        remove Parent from Orc\n");
    conflict(
        "rule Delete:\n    each: Hero\n    on tick:\n        destroy self\n"
        "rule Detach:\n    each: Enemy\n    on tick:\n        remove Parent from self\n");
    conflict("extern rule Delete:\n    each: Hero\n    on tick:\n        commands:\n            destroy\n" + detach);
    CHECK(analyze(kParent + erase + detach + kHealHero +
                  "rule Reset:\n    each: Health as h\n    on tick:\n        h.hp = 0\n")
              .errors()
              .size() == 2);
    CHECK(analyze(kParent + erase +
                  "rule Middle:\n    after: Delete\n    on tick:\n        destroy Knight\n"
                  "rule Detach:\n    after: Middle\n    on tick:\n        remove Parent from Orc\n")
              .clean());
    CHECK_FALSE(analyze(kParent + "rule Delete:\n    after: Detach\n    on tick:\n        destroy Knight\n"
                                  "rule Detach:\n    after: Delete\n    on tick:\n        remove Parent from Orc\n")
                    .clean());
    const auto same = analyze(kParent + erase + "rule Detach:\n    on tick:\n        remove Parent from Knight\n");
    INFO(describe(same));
    CHECK(same.clean());
    CHECK_FALSE(same.has_edge("Delete", "Detach"));
    CHECK(analyze(kParent + erase + "rule Other:\n    on tick:\n        destroy Orc\n").clean());
    CHECK(analyze(kParent + detach + "rule Other:\n    on tick:\n        remove Parent from Knight\n").clean());
    const auto ordered =
        analyze(kParent + erase + "rule Detach:\n    after: Delete\n    on tick:\n        remove Parent from Orc\n");
    CHECK(ordered.clean());
    CHECK(std::ranges::any_of(ordered.program.execution_graph.schedule_edges, [](const auto& edge) {
        return edge.channel_provenance.size() == 1 && edge.channel_provenance.front().contains("game.Parent");
    }));
}

namespace {

const std::string kSprout = "template Sprout:\n    Health\n";
const std::string kVine   = "template Vine:\n    Health\n    Parent:\n        parent = Knight\n";

// A rule on `tick` over `domain` ("each: Hero"), or over no entity when it is empty.
std::string rule(const std::string& name, const std::string& body, const std::string& domain = {}) {
    return "rule " + name + ":\n" + (domain.empty() ? "" : "    " + domain + "\n") + "    on tick:\n" + body;
}

std::string attach(const std::string& target, const std::string& parent) {
    return "        add Parent to " + target + ":\n            parent = " + parent + "\n";
}

const std::string kDestroyKnight = "        destroy Knight\n";
const std::string kSpawnAttached = "        spawn Sprout:\n            Parent:\n                parent = Knight\n";

}  // namespace

TEST_CASE("Commands that read parent links conflict with commands that change them", "[hierarchy-order]") {
    const auto conflict = [](const std::string& first, const std::string& second, const std::string& pair) {
        for (const auto& rules : {first + second, second + first}) {
            const auto result  = analyze(kParent + kSprout + kVine + rules);
            const auto message = describe(result);
            INFO(message);
            CHECK((result.unorientable("One", "Two") || result.unorientable("Two", "One")));
            const auto slash = pair.find('/');
            for (const auto& part : {std::string{"game.Parent"}, pair.substr(0, slash), pair.substr(slash + 1),
                                     std::string{"after: One"}, std::string{"after: Two"}}) {
                CHECK(message.contains(part));
            }
        }
    };
    const auto erase = rule("One", kDestroyKnight);
    conflict(erase, rule("Two", attach("Orc", "Knight")), "destroy/add");
    conflict(erase, rule("Two", attach("Knight", "Orc") + attach("Orc", "Knight")), "destroy/add");
    conflict(rule("One", "        destroy self\n", "each: Hero"),
             rule("Two", attach("self", "Knight"), "each: Enemy"),
             "destroy/add");
    conflict(rule("One", "        destroy self\n", "each: Hero"),
             rule("Two", attach("self", "Orc"), "each: Hero"),
             "destroy/add");
    conflict("extern rule One:\n    on tick:\n        commands:\n            destroy\n",
             rule("Two", attach("Orc", "Knight")),
             "destroy/add");
    conflict(erase, "extern rule Two:\n    on tick:\n        commands:\n            add Parent\n", "destroy/add");

    conflict(erase, rule("Two", "        spawn Vine()\n"), "destroy/spawn");
    conflict(erase, rule("Two", kSpawnAttached), "destroy/spawn");
    conflict(erase, rule("Two", "        let kid = spawn Vine()\n"), "destroy/spawn");
    conflict(erase, "extern rule Two:\n    on tick:\n        commands:\n            spawn Vine\n", "destroy/spawn");

    conflict(rule("One", attach("self", "Orc"), "each: Hero"),
             rule("Two", attach("self", "Knight"), "each: Enemy"),
             "add/add");
    conflict(rule("One", attach("Knight", "Orc")), rule("Two", attach("Orc", "Knight")), "add/add");
    conflict(rule("One", attach("self", "Orc"), "each: Hero"),
             rule("Two", "        remove Parent from self\n", "each: Enemy"),
             "add/remove");
}

TEST_CASE("Commands on parent links that commute stay free", "[hierarchy-order]") {
    const std::string tree = "template Tree:\n    Health\n    children:\n        entity Leaf:\n            Health\n";
    const auto free        = [&](const std::string& first, const std::string& second) {
        const auto result = analyze(kParent + kSprout + kVine + tree + first + second);
        INFO(describe(result));
        CHECK(result.clean());
        CHECK_FALSE(result.has_edge("One", "Two"));
    };
    const auto erase = rule("One", kDestroyKnight);
    free(erase, rule("Two", attach("Knight", "Orc")));
    free(erase, rule("Two", "        spawn Sprout()\n"));
    free(erase, rule("Two", "        spawn Tree()\n"));
    free(erase, "extern rule Two:\n    on tick:\n        commands:\n            spawn Sprout\n");
    for (const auto& spawn : {std::string{"        spawn Vine()\n"}, kSpawnAttached}) {
        free(rule("One", spawn), rule("Two", attach("Orc", "Knight")));
        free(rule("One", spawn), rule("Two", "        remove Parent from Orc\n"));
        free(rule("One", spawn), rule("Two", "        spawn Vine()\n"));
    }
}

TEST_CASE("An attachment and a destroy take an order from the author or from data", "[hierarchy-order]") {
    CHECK(analyze(kParent + rule("One", kDestroyKnight) + rule("Two", attach("Orc", "Knight"), "after: One")).clean());
    CHECK(analyze(kParent + kSprout + rule("One", kDestroyKnight, "after: Two") + rule("Two", kSpawnAttached)).clean());
    CHECK(analyze(kParent + rule("One", attach("Orc", "Knight")) + rule("Two", attach("Knight", "Orc"), "after: One"))
              .clean());
}

TEST_CASE("Attachments and destroys conflict through deliveries", "[hierarchy-order]") {
    const std::string setup = kParent + kSprout + "event Grow\nevent Sweep\n" + rule("A", "        emit Grow\n") +
                              rule("B", "        emit Sweep\n") + "rule Delete:\n    on Sweep:\n" + kDestroyKnight;
    for (const auto& grow : {kSpawnAttached, attach("Orc", "Knight")}) {
        const auto race = analyze(setup + "rule Link:\n    on Grow:\n" + grow);
        INFO(describe(race));
        CHECK(race.unorientable("A", "B"));
        CHECK(describe(race).contains("game.Link"));
        CHECK(describe(race).contains("game.Delete"));
    }
    CHECK(analyze(setup + "rule Link:\n    on Grow:\n        spawn Sprout()\n").clean());
}

TEST_CASE("Two runs of one handler that destroys or spawns an attached child conflict", "[hierarchy-order]") {
    const auto runs = [](const std::string& other) {
        return analyze(kParent + kSprout + "event Act:\n    flag: bool\n" +
                       rule("A", "        emit Act:\n            flag = true\n") +
                       rule("B", "        emit Act:\n            flag = false\n") +
                       "rule Choose:\n    on Act as a:\n        if a.flag:\n            destroy Knight\n        else:\n" +
                       other);
    };
    const auto attached = runs("            spawn Sprout:\n                Parent:\n                    parent = Knight\n");
    INFO(describe(attached));
    CHECK(attached.unorientable("A", "B"));
    CHECK(describe(attached).contains("game.Choose"));
    // Its runs still create entities in their order, but no parent link is involved.
    const auto root = runs("            spawn Sprout()\n");
    INFO(describe(root));
    CHECK(root.unorientable("A", "B"));
    CHECK_FALSE(describe(root).contains("game.Parent"));
}

TEST_CASE("Hierarchy commands conflict through deliveries", "[hierarchy-order]") {
    const std::string setup = kParent +
                              "event Cut\n"
                              "event Sweep\n"
                              "rule A:\n    on tick:\n        emit Cut\n";
    const std::string cut   = "rule CutLink:\n    on Cut:\n        remove Parent from Orc\n";
    const std::string sweep = "rule Delete:\n    on Sweep:\n        destroy Knight\n";
    const std::string emit  = "    on tick:\n        emit Sweep\n";
    const auto race         = analyze(setup + "rule B:\n" + emit + cut + sweep);
    INFO(describe(race));
    CHECK(race.unorientable("A", "B"));
    CHECK(describe(race).contains("game.CutLink"));
    CHECK(describe(race).contains("game.Delete"));
    CHECK(analyze(setup + "rule B:\n    after: A\n" + emit + cut + sweep).clean());
    CHECK(analyze(setup +
                  "event Relay\nrule B:\n    on tick:\n        emit Relay\n"
                  "rule Later:\n    on Relay:\n        emit Sweep\n" +
                  cut + sweep)
              .clean());
    const auto repeated = analyze(kParent +
                                  "event Act:\n    flag: bool\n"
                                  "rule A:\n    on tick:\n        emit Act:\n            flag = true\n"
                                  "rule B:\n    on tick:\n        emit Act:\n            flag = false\n"
                                  "rule Choose:\n    on Act as a:\n        if a.flag:\n            destroy Knight\n"
                                  "        else:\n            remove Parent from Orc\n");
    INFO(describe(repeated));
    CHECK(repeated.unorientable("A", "B"));
    CHECK(describe(repeated).contains("game.Choose"));
}

TEST_CASE("Disjoint domains: two archetypes assign one field with no edge",
          "[semantic][handler-execution-graph][disjoint-domains]") {
    const auto analysis = analyze(kHealHero + kHurtEnemy);
    INFO(describe(analysis));
    CHECK(analysis.clean());
    CHECK_FALSE(analysis.has_edge("HealHero", "HurtEnemy"));
}

TEST_CASE("Disjoint domains: the two handlers share a dependency level",
          "[semantic][handler-execution-graph][disjoint-domains]") {
    const auto analysis = analyze(kHealHero + kHurtEnemy);
    INFO(describe(analysis));
    REQUIRE(analysis.clean());
    REQUIRE(analysis.level("HealHero").has_value());
    CHECK(analysis.level("HealHero") == analysis.level("HurtEnemy"));
}

TEST_CASE("Disjoint domains: variants of one state take arrows on their own row",
          "[semantic][handler-execution-graph][disjoint-domains]") {
    const auto analysis = analyze(
        "state Alert:\n"
        "    Calm -> Curious:\n"
        "        var calm: int = 0\n"
        "    Curious -> Hunting:\n"
        "        var curious: int = 0\n"
        "    Hunting -> Calm:\n"
        "        var hunting: int = 0\n"
        "entity Guard:\n"
        "    Alert\n"
        "rule Settle:\n"
        "    each:\n"
        "        Alert.Calm as c\n"
        "    on tick:\n"
        "        c.calm = 1\n"
        "        add Alert.Curious\n"
        "rule Look:\n"
        "    each:\n"
        "        Alert.Curious as c\n"
        "    on tick:\n"
        "        c.curious = 1\n"
        "        add Alert.Hunting\n"
        "rule Hunt:\n"
        "    each:\n"
        "        Alert.Hunting as h\n"
        "    on tick:\n"
        "        h.hunting = 1\n"
        "        add Alert.Calm\n");
    INFO(describe(analysis));
    CHECK(analysis.clean());
    CHECK_FALSE(analysis.has_edge("Settle", "Look"));
    CHECK_FALSE(analysis.has_edge("Look", "Hunt"));
    CHECK_FALSE(analysis.has_edge("Settle", "Hunt"));
}

TEST_CASE("Disjoint domains: without: proves the split", "[semantic][handler-execution-graph][disjoint-domains]") {
    const auto analysis = analyze(
        "trait Unit:\n"
        "    var speed: float = 0.0\n"
        "trait Frozen\n"
        "entity Runner:\n"
        "    Unit\n"
        "entity Statue:\n"
        "    Unit\n"
        "    Frozen\n"
        "rule Run:\n"
        "    each:\n"
        "        Unit as u\n"
        "    without: Frozen\n"
        "    on tick:\n"
        "        u.speed = 2.0\n"
        "rule Hold:\n"
        "    each:\n"
        "        Unit as u\n"
        "        Frozen\n"
        "    on tick:\n"
        "        u.speed = 0.0\n");
    INFO(describe(analysis));
    CHECK(analysis.clean());
    CHECK_FALSE(analysis.has_edge("Run", "Hold"));
}

TEST_CASE("Disjoint domains: own-row adds with fields don't conflict",
          "[semantic][handler-execution-graph][disjoint-domains]") {
    const auto analysis = analyze(
        "trait Boost:\n"
        "    var power: int = 0\n"
        "trait Charged\n"
        "entity Spark:\n"
        "    Hero\n"
        "    Charged\n"
        "rule BoostHero:\n"
        "    each:\n"
        "        Hero\n"
        "    without: Boost\n"
        "    on tick:\n"
        "        add Boost:\n"
        "            power = 1\n"
        "rule BoostEnemy:\n"
        "    each:\n"
        "        Enemy\n"
        "    without: Boost\n"
        "    on tick:\n"
        "        add Boost:\n"
        "            power = 2\n");
    INFO(describe(analysis));
    CHECK(analysis.clean());
    CHECK_FALSE(analysis.has_edge("BoostHero", "BoostEnemy"));
}

TEST_CASE("Disjoint domains: an archetype that carries both keeps the conflict and is named",
          "[semantic][handler-execution-graph][disjoint-domains]") {
    const auto analysis = analyze(
        "entity Traitor:\n"
        "    Hero\n"
        "    Enemy\n"
        "    Health\n" +
        kHealHero + kHurtEnemy);
    INFO(describe(analysis));
    REQUIRE(analysis.unorientable("HealHero", "HurtEnemy"));
    const auto errors = analysis.errors();
    CHECK(std::ranges::any_of(errors, [](const std::string& message) {
        return message.contains("game.Enemy, game.Health, game.Hero") && message.contains("game.Traitor");
    }));
}

TEST_CASE("Disjoint domains: nested domains conflict without naming a joining archetype",
          "[semantic][handler-execution-graph][disjoint-domains]") {
    const auto analysis = analyze(kHealHero +
                                  "rule HealAll:\n"
                                  "    each:\n"
                                  "        Health as h\n"
                                  "    on tick:\n"
                                  "        h.hp = 5\n");
    INFO(describe(analysis));
    REQUIRE(analysis.unorientable("HealAll", "HealHero"));
    CHECK(std::ranges::none_of(analysis.errors(),
                               [](const std::string& message) { return message.contains("meet only in"); }));
}

TEST_CASE("Disjoint domains: a named read keeps the conflict", "[semantic][handler-execution-graph][disjoint-domains]") {
    const auto analysis = analyze(
        "entity Boss:\n"
        "    Health\n"
        "rule HealHero:\n"
        "    each:\n"
        "        Hero\n"
        "        Health as h\n"
        "    on tick:\n"
        "        h.hp = Boss[Health].hp\n" +
        kHurtEnemy);
    INFO(describe(analysis));
    CHECK(analysis.unorientable("HealHero", "HurtEnemy"));
}

TEST_CASE("Disjoint domains: a pair rule keeps the conflict", "[semantic][handler-execution-graph][disjoint-domains]") {
    const auto analysis = analyze(kHealHero +
                                  "rule Strike:\n"
                                  "    pairs:\n"
                                  "        a:\n"
                                  "            Enemy\n"
                                  "            Health\n"
                                  "        b:\n"
                                  "            Hero\n"
                                  "    limit: 1 per a\n"
                                  "    on tick:\n"
                                  "        a[Health].hp = 1\n");
    INFO(describe(analysis));
    CHECK(analysis.unorientable("HealHero", "Strike"));
}

TEST_CASE("Disjoint domains: a where: split keeps the conflict", "[semantic][handler-execution-graph][disjoint-domains]") {
    const auto analysis = analyze(
        "rule HealBlue:\n"
        "    each:\n"
        "        Health as h\n"
        "    where: h.team == 1\n"
        "    on tick:\n"
        "        h.hp = 10\n"
        "rule HealRed:\n"
        "    each:\n"
        "        Health as h\n"
        "    where: h.team == 2\n"
        "    on tick:\n"
        "        h.hp = 1\n");
    INFO(describe(analysis));
    CHECK(analysis.unorientable("HealBlue", "HealRed"));
}

TEST_CASE("Disjoint domains: an order-sensitive consumer of own-row adds still conflicts",
          "[semantic][handler-execution-graph][disjoint-domains]") {
    const auto analysis = analyze(
        "trait Marked\n"
        "trait Tally:\n"
        "    var last: int = 0\n"
        "entity Counter:\n"
        "    Tally\n"
        "rule MarkHero:\n"
        "    each:\n"
        "        Hero\n"
        "    without: Marked\n"
        "    on tick:\n"
        "        add Marked\n"
        "rule MarkEnemy:\n"
        "    each:\n"
        "        Enemy\n"
        "    without: Marked\n"
        "    on tick:\n"
        "        add Marked\n"
        "rule Record:\n"
        "    each:\n"
        "        Health as h\n"
        "    on added Marked:\n"
        "        Counter[Tally].last = h.hp\n");
    INFO(describe(analysis));
    CHECK(analysis.unorientable("MarkEnemy", "MarkHero"));
}

namespace {

const std::string kMark =
    "trait Mark:\n"
    "    var glow: int = 0\n"
    "    var size: int = 0\n"
    "trait Flag\n";

std::string project_line(const std::string& trait, const std::string& to, const std::string& field) {
    const auto head = "        project " + trait + to;
    return field.empty() ? head + "\n" : head + ":\n            " + field + " = 1\n";
}

std::string each_projector(const std::string& rule,
                           const std::string& domain,
                           const std::string& field,
                           const std::string& clause = {}) {
    return "rule " + rule + ":\n    each: " + domain + "\n" + clause + "    on tick:\n" +
           project_line(field.empty() ? "Flag" : "Mark", "", field);
}

std::string pair_projector(const std::string& rule,
                           const std::string& target,
                           const std::string& field,
                           const std::string& clause = {}) {
    return "rule " + rule + ":\n    pairs:\n        a: Health\n        b: " + target + "\n" + clause +
           "    on tick:\n" + project_line(field.empty() ? "Flag" : "Mark", " to b", field);
}

std::string named_projector(const std::string& rule, const std::string& entity) {
    return "rule " + rule + ":\n    on tick:\n" + project_line("Mark", " to " + entity, "glow");
}

const std::string kTraitor =
    "entity Traitor:\n"
    "    Hero\n"
    "    Enemy\n";

}  // namespace

TEST_CASE("Projection conflicts: one field and one entity need an order in every kind of rule",
          "[semantic][handler-execution-graph][projected-traits][unorientable]") {
    const auto rules =
        GENERATE(std::pair{pair_projector("Grow", "Hero", "glow"), pair_projector("Paint", "Hero", "glow")},
                 std::pair{pair_projector("Grow", "Hero", "glow"), each_projector("Paint", "Hero", "glow")},
                 std::pair{each_projector("Grow", "Hero", "glow"), each_projector("Paint", "Hero", "glow")});
    for (const auto& body : {rules.first + rules.second, rules.second + rules.first}) {
        const auto analysis = analyze(kMark + body);
        INFO(describe(analysis));
        REQUIRE(analysis.errors().size() == 1);
        CHECK(analysis.errors()[0] ==
              "unorientable conflict between 'game.Grow/on game.tick' and 'game.Paint/on game.tick' on game.Mark.glow "
              "(Grow: project, Paint: project); nothing orders them: add 'after: Paint/on tick' to the Grow/on tick "
              "handler, or 'after: Grow/on tick' to the Paint/on tick handler");
    }
}

TEST_CASE("Projection conflicts: different fields and markers need no order",
          "[semantic][handler-execution-graph][projected-traits]") {
    const auto rules    = GENERATE(pair_projector("Grow", "Hero", "glow") + pair_projector("Paint", "Hero", "size"),
                                   pair_projector("Grow", "Hero", "glow") + each_projector("Paint", "Hero", "size"),
                                   each_projector("Grow", "Hero", "glow") + each_projector("Paint", "Hero", "size"),
                                   each_projector("Grow", "Hero", "") + each_projector("Paint", "Hero", ""),
                                   pair_projector("Grow", "Hero", "") + each_projector("Paint", "Hero", ""));
    const auto analysis = analyze(kMark + rules);
    INFO(describe(analysis));
    CHECK(analysis.clean());
    CHECK_FALSE(analysis.has_edge("Grow", "Paint"));
}

TEST_CASE("Projection conflicts: an explicit order settles one field",
          "[semantic][handler-execution-graph][projected-traits]") {
    const auto analysis = analyze(kMark + pair_projector("Grow", "Hero", "glow", "    after: Paint\n") +
                                  pair_projector("Paint", "Hero", "glow"));
    INFO(describe(analysis));
    CHECK(analysis.clean());
    CHECK(analysis.level("Paint") < analysis.level("Grow"));
}

TEST_CASE("Projection conflicts: targets no entity joins need no order",
          "[semantic][handler-execution-graph][projected-traits][disjoint-domains]") {
    const auto rules = GENERATE(pair_projector("Grow", "Hero", "glow") + pair_projector("Paint", "Enemy", "glow"),
                                pair_projector("Grow", "Hero", "glow") + each_projector("Paint", "Enemy", "glow"));
    SECTION("no archetype carries both") {
        const auto analysis = analyze(kMark + rules);
        INFO(describe(analysis));
        CHECK(analysis.clean());
        CHECK_FALSE(analysis.has_edge("Grow", "Paint"));
    }
    SECTION("one archetype joins them and is named") {
        const auto analysis = analyze(kMark + kTraitor + rules);
        INFO(describe(analysis));
        REQUIRE(analysis.unorientable("Grow", "Paint"));
        CHECK(analysis.errors()[0].contains("meet only in entities with game.Enemy, game.Hero"));
        CHECK(analysis.errors()[0].contains("game.Traitor"));
    }
}

TEST_CASE("Projection conflicts: a target no entity matches meets nothing",
          "[semantic][handler-execution-graph][projected-traits][disjoint-domains]") {
    const auto analysis = analyze(kMark + "trait Ghost\n" + pair_projector("Grow", "Hero", "glow") +
                                  pair_projector("Paint", "Ghost", "glow"));
    INFO(describe(analysis));
    REQUIRE(analysis.errors().size() == 1);
    CHECK(analysis.errors()[0].contains("'game.Paint' never runs"));
}

TEST_CASE("Projection conflicts: two named entities never meet",
          "[semantic][handler-execution-graph][projected-traits]") {
    const auto apart = analyze(kMark + named_projector("Grow", "Knight") + named_projector("Paint", "Orc"));
    INFO(describe(apart));
    CHECK(apart.clean());
    const auto same = analyze(kMark + named_projector("Grow", "Knight") + named_projector("Paint", "Knight"));
    INFO(describe(same));
    CHECK(same.unorientable("Grow", "Paint"));
}

TEST_CASE("Projection conflicts: a trait the rule itself projects proves no split",
          "[semantic][handler-execution-graph][projected-traits][disjoint-domains]") {
    const auto make = each_projector("Make", "Hero", "glow", "    without: Mark\n");
    const std::string read =
        "rule Read:\n"
        "    each:\n"
        "        Mark as m\n"
        "        Health as h\n"
        "    on tick:\n"
        "        h.hp = m.glow\n";
    for (const auto& body : {make + read, read + make}) {
        const auto analysis = analyze(kMark + body);
        INFO(describe(analysis));
        CHECK(analysis.clean());
        CHECK(analysis.level("Make") < analysis.level("Read"));
    }
}

TEST_CASE("Projection conflicts: a reader conflicts on a field the projection does not name",
          "[semantic][handler-execution-graph][projected-traits][unorientable]") {
    const auto analysis = analyze(kMark +
                                  "rule Make:\n"
                                  "    each:\n"
                                  "        Hero\n"
                                  "        Health as h\n"
                                  "    on tick:\n"
                                  "        project Mark:\n"
                                  "            glow = h.hp\n"
                                  "rule Read:\n"
                                  "    each:\n"
                                  "        Mark as m\n"
                                  "        Health as h\n"
                                  "    on tick:\n"
                                  "        h.hp = m.size\n");
    INFO(describe(analysis));
    REQUIRE(analysis.unorientable("Make", "Read"));
    CHECK(analysis.errors()[0].contains("game.Mark.size (Make: project, Read: read)"));
}

TEST_CASE("Projection conflicts: event consumers follow the same rule",
          "[semantic][handler-execution-graph][projected-traits]") {
    const auto program = [](const std::string& second_field) {
        return kMark +
               "event Hit\n"
               "event Heal\n"
               "rule A:\n"
               "    each: Hero\n"
               "    on tick:\n"
               "        emit Hit to self\n"
               "rule B:\n"
               "    each: Hero\n"
               "    on tick:\n"
               "        emit Heal to self\n"
               "rule OnHit:\n"
               "    each: Hero\n"
               "    on Hit:\n" +
               project_line("Mark", "", "glow") +
               "rule OnHeal:\n"
               "    each: Hero\n"
               "    on Heal:\n" +
               project_line("Mark", "", second_field);
    };
    const auto apart = analyze(program("size"));
    INFO(describe(apart));
    CHECK(apart.clean());
    const auto same = analyze(program("glow"));
    INFO(describe(same));
    CHECK(same.unorientable("A", "B"));
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
