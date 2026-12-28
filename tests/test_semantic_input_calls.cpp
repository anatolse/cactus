#include "linked_program.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>

using namespace cactus;

namespace {

const std::string kHeader =
    "module game\n"
    "use std.input as inp\n"
    "use std.math.quat as quat\n"
    "input Fire: button\n"
    "    key = inp.Key.F\n"
    "trait P:\n"
    "    var v: vec2\n"
    "    var w: vec3\n"
    "    var k: float = 1.0\n"
    "    var turn: quat = quat.identity()\n"
    "entity Thing:\n"
    "    P\n";

const std::string kPad =
    "module pad\n"
    "use std.input as inp\n"
    "pub input Jump: button\n"
    "    key = inp.Key.J\n"
    "input Secret: button\n"
    "    key = inp.Key.K\n";

cactus_test::LinkedProgram link(const std::string& name, const std::string& body, const std::string& header = kHeader) {
    return cactus_test::link_sources(std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "semantic_input_calls" / name,
                                     {{"game", header + body}, {"pad", kPad}},
                                     "game");
}

std::string rule(const std::string& name, const std::string& statement) {
    return "rule " + name + ":\n    each: P as p\n    on input:\n        " + statement + "\n";
}

const HandlerContract& contract(const cactus_test::LinkedProgram& linked, const std::string& name) {
    const auto& handlers = linked.program->execution_graph.handlers;
    const auto found     = std::ranges::find_if(
        handlers, [&](const HandlerNode& handler) { return handler.identity.rule.local_name == name; });
    REQUIRE(found != handlers.end());
    return found->contract;
}

}  // namespace

TEST_CASE("Hiding and reading a control need an order in both spellings", "[semantic][input]") {
    for (const std::string call : {"input", "inp"}) {
        const auto linked = link("order_" + call,
                                 rule("Hide", call + ".consume(Fire)") +
                                     rule("Shoot", "if " + call + ".pressed(Fire):\n            p.k = 2.0"));
        INFO(linked.describe());
        REQUIRE(linked.has_errors());
        CHECK(linked.describe().contains("unorientable conflict between 'game.Hide/on std.core.input' and "
                                         "'game.Shoot/on std.core.input' on effect input"));
    }
}

TEST_CASE("Both spellings of an input call give one contract", "[semantic][input]") {
    const auto linked = link("contracts",
                             rule("One", "p.k = input.wheel_delta()") +
                                 "rule Two:\n    each: P as p\n    after: One\n    on input:\n"
                                 "        p.k = inp.wheel_delta()\n");
    INFO(linked.describe());
    REQUIRE(linked.program.has_value());
    CHECK(contract(linked, "One").effects == std::unordered_set<std::string>{"input"});
    CHECK(contract(linked, "One").effects == contract(linked, "Two").effects);
    CHECK(contract(linked, "One").effect_acts.empty());
}

TEST_CASE("Reading input leaves the row order free and hiding it does not", "[semantic][input]") {
    const auto linked = link("rows", rule("Read", "p.k = input.wheel_delta()"));
    REQUIRE(linked.program.has_value());
    CHECK(contract(linked, "Read").iteration_order == IterationOrder::Free);
    const auto hiding = link("rows_hide", rule("Hide", "input.consume(Fire)"));
    REQUIRE(hiding.program.has_value());
    CHECK(contract(hiding, "Hide").iteration_order == IterationOrder::Creation);
}

TEST_CASE("Input calls have the result type of their function", "[semantic][input]") {
    CHECK_FALSE(link("delta", rule("Move", "let step = input.mouse_delta()\n        p.v += step * p.k")).has_errors());
    const auto wrong = link("delta_wrong", rule("Move", "p.w += input.mouse_delta()"));
    INFO(wrong.describe());
    CHECK(wrong.has_errors());
}

TEST_CASE("An input call is not a pure predicate", "[semantic][input]") {
    const auto linked = link("predicate",
                             "rule Move:\n    each: P as p\n    where:\n        input.pressed(Fire)\n    on input:\n"
                             "        p.k = 1.0\n");
    CHECK(linked.has_errors());
}

TEST_CASE("Unknown input functions and a missing import are errors", "[semantic][input]") {
    const auto unknown = link("unknown", rule("Move", "input.jump(Fire)"));
    INFO(unknown.describe());
    CHECK(unknown.describe().contains("unknown function 'jump' in module 'std.input'"));
    const auto missing =
        link("missing", rule("Move", "p.k = input.wheel_delta()"), "module game\nuse std.core\ntrait P:\n    var k: float = 1.0\n");
    INFO(missing.describe());
    CHECK(missing.describe().contains("`input.wheel_delta` needs `use std.input`"));
}

TEST_CASE("Only a public action of another module can be used", "[semantic][input]") {
    const auto header = "module game\nuse pad as pad\n" + kHeader.substr(kHeader.find("use std.input"));
    const auto shown  = link("pub", rule("Move", "if input.pressed(pad.Jump):\n            p.k = 2.0"), header);
    INFO(shown.describe());
    CHECK_FALSE(shown.has_errors());
    const auto hidden = link("private", rule("Move", "if input.pressed(pad.Secret):\n            p.k = 2.0"), header);
    INFO(hidden.describe());
    CHECK(hidden.describe().contains("input 'Secret' is not public in module 'pad'"));
}

TEST_CASE("Arithmetic with an unknown operand gives no guessed type", "[semantic][types]") {
    const auto linked =
        link("unknown_operand",
             rule("Move", "let step = quat.up(p.turn) * p.v.y - quat.right(p.turn) * p.v.x\n        p.w += step * p.k"));
    INFO(linked.describe());
    CHECK_FALSE(linked.has_errors());
    const auto wrong = link("known_operand", rule("Move", "p.w += 2.0"));
    CHECK(wrong.has_errors());
}

TEST_CASE("A func cannot read input", "[semantic][input]") {
    const auto linked = link("func", "func pointer_x() float:\n    return input.mouse_position().x\n");
    INFO(linked.describe());
    CHECK(linked.describe().contains("func 'pointer_x' cannot call 'mouse_position'"));
}
