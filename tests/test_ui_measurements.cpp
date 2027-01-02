// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "frontend/parallel_batches.hpp"
#include "linked_program.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <filesystem>
#include <string>
#include <unordered_set>

using namespace cactus;

namespace {

const std::string kHeader = R"(module game
use std.core
use std.ui as ui
asset Crate: texture = "crate.png"
trait Label:
    var text: string = "abc"
    var size: vec2
trait Wide:
    var size: vec2
trait Tall:
    var size: vec2
entity Root:
    Label
entity Kid:
    Label
    Parent:
        parent = Root
)";

cactus_test::LinkedProgram link(const std::string& rules) {
    static int next_case = 0;
    const auto dir =
        std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "ui_measurements" / ("case" + std::to_string(next_case++));
    return cactus_test::link_sources(dir, {{"game", kHeader + rules}}, "game");
}

const HandlerNode& handler(const cactus_test::LinkedProgram& linked, const std::string& name) {
    const auto& handlers = linked.program->execution_graph.handlers;
    const auto found     = std::ranges::find(
        handlers, name, [](const HandlerNode& node) { return node.identity.rule.local_name; });
    REQUIRE(found != handlers.end());
    return *found;
}

std::string measure(const std::string& rule, const std::string& trait, const std::string& call) {
    return "rule " + rule + ":\n    each: Label as label\n    on late_tick:\n        project " + trait +
           ":\n            size = " + call + "\n";
}

}  // namespace

TEST_CASE("two rules measure in one phase without an order", "[semantic][ui]") {
    const std::string call =
        GENERATE("ui.text_size(label.text, 16)", "ui.texture_size(Crate)", "ui.window_size()");
    CAPTURE(call);
    const auto linked = link(measure("First", "Wide", call) + measure("Second", "Tall", call));
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    CHECK(handler(linked, "First").contract.effect_acts.empty());
}

TEST_CASE("each UI measurement names what it observes", "[semantic][ui]") {
    const auto linked = link(measure("Text", "Wide", "ui.text_size(label.text, 16)") +
                             measure("Window", "Tall", "ui.window_size()") +
                             "rule Texture:\n    each: Label as label\n    on late_tick:\n"
                             "        label.size = ui.texture_size(Crate)\n");
    INFO(linked.describe());
    REQUIRE(linked.program.has_value());
    using Domains = std::unordered_set<std::string>;
    CHECK(handler(linked, "Text").contract.effects == Domains{});
    CHECK(handler(linked, "Window").contract.effects == Domains{"window"});
    CHECK(handler(linked, "Texture").contract.effects == Domains{"assets"});
    CHECK_FALSE(parallel_eligible(handler(linked, "Texture"), *linked.program));
}

TEST_CASE("a tree walk measures text", "[semantic][ui]") {
    const auto linked = link(R"(rule Top:
    each: Label as label
    without: Parent
    on late_tick:
        project Wide:
            size = ui.text_size(label.text, 16)
rule Down:
    pairs:
        item: Label, Parent
        above: Wide
    where:
        item[Parent].parent == above
    on late_tick:
        project Wide to item:
            size = above[Wide].size + ui.text_size(item[Label].text, 16) + ui.window_size()
)");
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    const auto& down = handler(linked, "Down").identity;
    CHECK(std::ranges::any_of(linked.program->execution_graph.tree_walks, [&](const TreeWalk& walk) {
        return walk.parents_first && std::ranges::contains(walk.handlers, down);
    }));
}

TEST_CASE("a constant cannot call a UI measurement", "[semantic][ui]") {
    const auto text = link("const:\n    SIZE: vec2 = ui.text_size(\"A\", 16)\n");
    INFO(text.describe());
    CHECK(text.describe().contains("call to 'ui.text_size' needs the font, which loads after constants"));
    const std::string call = GENERATE("ui.texture_size(Crate)", "ui.window_size()");
    CAPTURE(call);
    CHECK(link("const:\n    SIZE: vec2 = " + call + "\n").has_errors());
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access)
