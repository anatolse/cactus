// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "linked_program.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace cactus;
using namespace cactus_test;
namespace fs = std::filesystem;

namespace {

const std::string kPrelude = R"(module game
use std.core
pub trait Node:
    var own: int = 1
pub trait Stack
pub trait Grid
pub trait Total:
    var sum: int = 0
    var deep: int = 0
pub trait Other:
    var sum: int = 0
event Resized
entity Root:
    Node
    Stack
    Grid
entity Kid:
    Node
    Parent:
        parent = Root
)";

const std::string kTop = R"(rule Top:
    each: Node as n
    without: Parent
    on late_tick:
        project Total:
            sum = n.own
)";

LinkedProgram linked(const std::map<std::string, std::string>& modules, const std::string& entry) {
    static int next_case = 0;
    const auto dir = fs::path(CACTUS_TEST_BINARY_DIR) / "tree_walks" / ("case" + std::to_string(next_case++));
    return link_sources(dir, modules, entry);
}

LinkedProgram game(const std::string& rules) {
    return linked({{"game", kPrelude + rules}}, "game");
}

struct Down {
    std::string name    = "Down";
    std::string clauses = {};  // before `where:`
    std::string folds   = {};
    std::string above   = "Node, Total";
    std::string value   = "item[Node].own + above[Total].sum";
    std::string extra   = {};
    std::string trigger = "late_tick";
};

std::string down(const Down& rule = {}) {
    return "rule " + rule.name + ":\n    pairs:\n        item: Node, Parent\n        above: " + rule.above + "\n" +
           rule.clauses + "    where: item[Parent].parent == above\n" + rule.folds + "    on " + rule.trigger +
           ":\n        project Total to item:\n            sum = " + rule.value + "\n" + rule.extra;
}

std::string up(const std::string& target = "Total", const std::string& read = "Total", const std::string& name = "Up") {
    return "rule " + name + ":\n    pairs:\n        item: Node\n        child: Node, " + read +
           ", Parent\n    where: child[Parent].parent == item\n    reduce per item:\n        below = sum(child[" + read +
           "].sum)\n    on late_tick:\n        project " + target + " to item:\n            sum = item[Node].own + below\n";
}

std::vector<std::string> errors_of(const LinkedProgram& program) {
    std::vector<std::string> errors;
    for (const auto& diagnostic : program.diagnostics) {
        if (diagnostic.level == DiagnosticLevel::Error) {
            errors.push_back(diagnostic.message);
        }
    }
    return errors;
}

std::string only_error(const std::string& rules) {
    const auto program = game(rules);
    INFO(program.describe());
    const auto errors = errors_of(program);
    REQUIRE(errors.size() == 1);
    return errors.front();
}

const TreeWalk& only_walk(const LinkedProgram& program) {
    INFO(program.describe());
    REQUIRE(errors_of(program).empty());
    REQUIRE(program.program->execution_graph.tree_walks.size() == 1);
    return program.program->execution_graph.tree_walks.front();
}

std::vector<std::string> rules_of(const TreeWalk& walk) {
    std::vector<std::string> names;
    for (const auto& handler : walk.handlers) {
        names.push_back(handler.rule.local_name);
    }
    return names;
}

std::size_t position(const LinkedProgram& program, const std::string& rule) {
    const auto& order = program.program->execution_graph.stable_topological_order;
    const auto found  = std::ranges::find(order, rule, [](const HandlerIdentity& id) { return id.rule.local_name; });
    REQUIRE(found != order.end());
    return static_cast<std::size_t>(found - order.begin());
}

}  // namespace

TEST_CASE("Tree walks: a read of the parent walks down", "[tree-walks]") {
    const auto program = game(kTop + down());
    CHECK(only_walk(program).parents_first);
    CHECK(rules_of(only_walk(program)) == std::vector<std::string>{"Down"});
    CHECK(position(program, "Top") < position(program, "Down"));
}

TEST_CASE("Tree walks: a read of the children walks up", "[tree-walks]") {
    const auto program = game(up());
    CHECK_FALSE(only_walk(program).parents_first);
}

TEST_CASE("Tree walks: the binding order does not decide the direction", "[tree-walks]") {
    const auto program = game(kTop + R"(rule Down:
    pairs:
        above: Node, Total as t
        item: Node, Parent
    where: above == item[Parent].parent and above[Node].own > 0
    on late_tick:
        project Total to item:
            sum = t.sum + 1
)");
    CHECK(only_walk(program).parents_first);
}

TEST_CASE("Tree walks: a rule that reads no own projection is no walk", "[tree-walks]") {
    const auto program = game(kTop + down({.above = "Node", .value = "above[Node].own"}) + up("Other", "Total"));
    INFO(program.describe());
    REQUIRE(errors_of(program).empty());
    CHECK(program.program->execution_graph.tree_walks.empty());
}

TEST_CASE("Tree walks: a target that keeps its trait is no read of it", "[tree-walks]") {
    const std::string seed = "rule Seed:\n    each: Node\n    on late_tick:\n        project Total\n";
    const auto patch       = R"(rule Patch:
    pairs:
        item: Total, Parent
        above: Node
    where: item[Parent].parent == above
    on late_tick:
        project Total to item:
            deep = above[Node].own
)";
    const auto program = game(seed + patch);
    INFO(program.describe());
    REQUIRE(errors_of(program).empty());
    CHECK(program.program->execution_graph.tree_walks.empty());

    const auto walk = game(seed + R"(rule Down:
    pairs:
        item: Total, Parent
        above: Total
    where: item[Parent].parent == above
    on late_tick:
        project Total to item:
            sum = above[Total].sum + 1
)");
    CHECK(only_walk(walk).parents_first);
}

TEST_CASE("Tree walks: a unary rule keeps its fixed rows", "[tree-walks]") {
    const auto program = game("rule Mark:\n    each: Node\n    without: Total\n    on tick:\n        project Total\n");
    INFO(program.describe());
    REQUIRE(errors_of(program).empty());
    CHECK(program.program->execution_graph.tree_walks.empty());
}

TEST_CASE("Tree walks: rules that read each other's projections run as one walk", "[tree-walks]") {
    const auto in_stack = down({.name = "InStack", .above = "Node, Total, Stack"});
    const auto in_grid  = down({.name = "InGrid", .clauses = "    after:\n        InStack\n", .above = "Node, Total, Grid"});
    const auto program  = game(in_grid + kTop + in_stack + R"(rule Read:
    each: Total as t
    on late_tick:
        emit Resized to self
)");
    CHECK(only_walk(program).parents_first);
    CHECK(rules_of(only_walk(program)) == std::vector<std::string>{"InStack", "InGrid"});
    CHECK(position(program, "Top") < position(program, "InStack"));
    CHECK(position(program, "InGrid") < position(program, "Read"));
}

TEST_CASE("Tree walks: two traits can carry one walk", "[tree-walks]") {
    const auto program = game(up("Other", "Total", "ToOther") + up("Total", "Other", "ToTotal"));
    CHECK_FALSE(only_walk(program).parents_first);
    CHECK(only_walk(program).handlers.size() == 2);
}

TEST_CASE("Tree walks: rules of two modules form one walk", "[tree-walks][linker]") {
    const auto in_grid = down({.name = "InGrid", .clauses = "    after:\n        g.InStack\n", .above = "g.Node, g.Total, g.Grid"});
    auto rules = in_grid;
    for (const auto& [plain, qualified] : {std::pair<std::string, std::string>{"item: Node", "item: g.Node"},
                                           {"project Total", "project g.Total"},
                                           {"item[Node]", "item[g.Node]"},
                                           {"above[Total]", "above[g.Total]"}}) {
        for (auto at = rules.find(plain); at != std::string::npos; at = rules.find(plain, at + qualified.size())) {
            rules.replace(at, plain.size(), qualified);
        }
    }
    const auto program = linked({{"game", kPrelude + kTop + down({.name = "InStack", .above = "Node, Total, Stack"})},
                                 {"more", "module more\nuse std.core\nuse game as g\n" + rules}},
                                "more");
    CHECK(rules_of(only_walk(program)) == std::vector<std::string>{"InStack", "InGrid"});
}

TEST_CASE("Tree walks: two rules that project one field need an order", "[tree-walks]") {
    const auto error = only_error(kTop + down({.name = "InStack", .above = "Node, Total, Stack"}) +
                                  down({.name = "InGrid", .above = "Node, Total, Grid"}));
    CHECK(error.contains("InStack"));
    CHECK(error.contains("InGrid"));
    CHECK(error.contains("game.Total.sum"));
    CHECK(error.contains("nothing orders them: add 'after: "));
}

TEST_CASE("Tree walks: a rule cannot run between two rules of a walk", "[tree-walks]") {
    const auto in_stack = down({.name = "InStack", .above = "Node, Total, Stack"});
    const auto in_grid  = down({.name = "InGrid", .clauses = "    after:\n        InStack\n        Between\n", .above = "Node, Total, Grid"});
    const auto program  = game(kTop + in_stack + in_grid + R"(rule Between:
    each: Node as n
    after:
        InStack
    on late_tick:
        n.own = 2
)");
    INFO(program.describe());
    CHECK(std::ranges::any_of(errors_of(program), [](const std::string& error) {
        return error.starts_with("handler cycle: ") && error.contains("Between") && error.contains("InStack") &&
               error.contains("InGrid");
    }));
}

TEST_CASE("Tree walks: opposite directions are rejected", "[tree-walks]") {
    const auto error = only_error(up("Total", "Other") + R"(rule Down:
    pairs:
        item: Node, Parent
        above: Node, Total
    where: item[Parent].parent == above
    on late_tick:
        project Other to item:
            sum = above[Total].sum
)");
    CHECK(error.contains("'game.Up' reads `Other` of the child `child`"));
    CHECK(error.contains("'game.Down' reads `Total` of the parent `above`"));
    CHECK(error.contains("both directions"));
}

TEST_CASE("Tree walks: a read that goes no step is rejected", "[tree-walks]") {
    CHECK(only_error(kTop + R"(rule Down:
    pairs:
        item: Node, Parent, Total
        above: Node, Total
    where: item[Parent].parent == above
    on late_tick:
        project Total to item:
            sum = above[Total].sum + item[Total].deep
)")
              .contains("reads `Total` of the target `item`"));
    const auto siblings = only_error(R"(rule Slots:
    pairs:
        item: Node
        other: Node, Total
    where: older(other, item)
    on late_tick:
        project Total to item:
            sum = other[Total].sum
)");
    CHECK(siblings.contains("reads `Total` of `other`"));
    CHECK(siblings.contains("neither the parent nor a child of the target `item`"));
}

TEST_CASE("Tree walks: a match on a binding is a read through it", "[tree-walks]") {
    const auto walk = [](const std::string& before, const std::string& subject) {
        return kTop + "rule Down:\n    pairs:\n        item: Node, Parent\n        above: Node\n"
                      "    where: item[Parent].parent == above\n    on late_tick:\n" +
               before + "        match " + subject +
               ":\n            Total as outer =>\n                project Total to item:\n"
               "                    sum = outer.sum + 1\n";
    };
    const auto program = game(walk("", "above"));
    INFO(program.describe());
    REQUIRE_FALSE(program.has_errors());
    CHECK(program.program->execution_graph.tree_walks.size() == 1);
    CHECK(only_error(walk("", "item")).contains("reads `Total` of the target `item`"));
    CHECK(only_error(walk("        let it: entity_id = above\n", "it")).contains("such read must go one `Parent` step"));
}

TEST_CASE("Tree walks: a step back through the own entry is rejected", "[tree-walks]") {
    const auto error = only_error(up("Other", "Total") + R"(rule Finish:
    each: Node, Other as o
    on late_tick:
        project Total:
            sum = o.sum
)");
    CHECK(error.contains("'game.Finish'"));
    CHECK(error.contains("one `Parent` step"));
}

TEST_CASE("Tree walks: a rule of a walk only projects to its target", "[tree-walks]") {
    const auto blocked = [](const Down& rule, const std::string& reason) {
        const auto error = only_error(kTop + down(rule));
        INFO(error);
        CHECK(error.contains(reason));
    };
    blocked({.extra = "        emit Resized to item\n"}, "may only project to its target");
    blocked({.extra = "        destroy item\n"}, "may only project to its target");
    blocked({.extra = "        project Other to above\n"}, "may only project to its target");
    blocked({.clauses = "    after:\n        Top\n", .extra = "        Root[Node].own = 2\n"},
            "has `Root[Node].own =`, but it may only project to its target");
    blocked({.folds = "    limit: 1\n"}, "`limit:`");
    blocked({.clauses = "    order by: item[Node].own\n"}, "`order by:`");
    blocked({.folds = "    repeat: 2\n"}, "a repeating rule may only write fields");
    blocked({.trigger = "Resized"}, "needs a phase");
}

TEST_CASE("Tree walks: a clause that reads what the walk projects is read per row", "[tree-walks]") {
    const auto program = game(kTop + R"(rule Down:
    pairs:
        item: Node, Parent
        above: Total
    where:
        item[Parent].parent == above
        above[Total].sum > 0
        above[Total].deep == 0
    on late_tick:
        project Total to item:
            sum = above[Total].sum + 1
)");
    REQUIRE(only_walk(program).handlers.size() == 1);
    const auto& handlers = program.program->execution_graph.handlers;
    const auto found     = std::ranges::find(handlers, only_walk(program).handlers.front(), &HandlerNode::identity);
    REQUIRE(found != handlers.end());
    CHECK(found->contract.staging.where ==
          std::vector{ClauseStage::Row, ClauseStage::Row, ClauseStage::BindingRight});
}

TEST_CASE("Tree walks: a walk up needs one run per target", "[tree-walks]") {
    CHECK(only_error(R"(rule Up:
    pairs:
        item: Node
        child: Node, Total, Parent
    where: child[Parent].parent == item
    on late_tick:
        project Total to item:
            sum = child[Total].sum
)")
              .contains("`reduce per item:`"));
    for (const std::string group : {"", " per child"}) {
        auto rule = up();
        rule.replace(rule.find(" per item"), std::string(" per item").size(), group);
        const auto errors = errors_of(game(rule));
        REQUIRE_FALSE(errors.empty());
        CHECK(errors.front().contains("'item' is not available after `reduce:`"));
    }
}

TEST_CASE("Tree walks: an author is not asked to change Parent", "[tree-walks]") {
    const auto program = game(kTop + down());
    INFO(program.describe());
    CHECK(program.diagnostics.empty());
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
