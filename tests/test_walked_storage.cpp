// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "backends/cpp-entt/type_utils.hpp"
#include "linked_program.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>

using namespace cactus;
using cactus_test::LinkedProgram;

namespace {

LinkedProgram link_program(const std::string& name, const std::string& source) {
    return cactus_test::link_sources(
        std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "walked_storage" / name, {{"walk_case", source}}, "walk_case");
}

// What `rule` walks: its first handler's pass, a drawing rule's draw.
std::optional<SymbolId> walked(const LinkedProgram& linked, const std::string& module, const std::string& rule) {
    const auto id = make_symbol_id(SymbolKind::Rule, module, rule);
    const auto& program = *linked.program;
    const auto found    = std::ranges::find_if(program.ast->declarations, [&](const auto& declaration) {
        const auto* node = std::get_if<RuleNode>(&declaration);
        return node != nullptr && node->resolved_rule_id == id;
    });
    REQUIRE(found != program.ast->declarations.end());
    const auto& node   = std::get<RuleNode>(*found);
    const auto handler = std::ranges::find(program.execution_graph.handlers, id,
                                           [](const HandlerNode& candidate) { return candidate.identity.rule; });
    REQUIRE(handler != program.execution_graph.handlers.end());
    return EnttCodegenUtils::walked_storage(program, node, handler->identity);
}

SymbolId trait(const std::string& module, const std::string& name) {
    return make_symbol_id(SymbolKind::Trait, module, name);
}

const std::string kPlain = R"(module walk_case

use std.core

trait Speed:
    var x: float = 0.0

trait Tag

template Item():
    Speed
    Tag

rule Fill:
    on load:
        spawn Item()

rule Move:
    each:
        Speed as s
        Tag
    on tick:
        s.x += 1.0
)";

}  // namespace

TEST_CASE("Walked storage: a plain pass walks its first trait", "[walked-storage]") {
    const auto linked = link_program("plain", kPlain);
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    CHECK(walked(linked, "walk_case", "Move") == trait("walk_case", "Speed"));
}

TEST_CASE("Walked storage: a pass walks the trait fewer templates carry", "[walked-storage]") {
    const auto linked = link_program("rare", kPlain + R"(
trait Rare

template Plain():
    Speed

template Marked():
    Speed
    Rare

rule More:
    after: Fill
    on load:
        spawn Plain()
        spawn Marked()

rule Brake:
    each:
        Speed as s
        Rare
    after: Move
    on tick:
        s.x *= 0.5
)");
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    CHECK(walked(linked, "walk_case", "Brake") == trait("walk_case", "Rare"));
}

TEST_CASE("Walked storage: a trait another rule permutes by key is never walked", "[walked-storage]") {
    const auto linked = link_program("permuted", kPlain + R"(
rule Rank:
    each: Speed as s
    order by: s.x desc
    after: Move
    on tick:
        s.x -= 1.0

rule Count:
    each: Speed as s
    after: Rank
    on tick:
        s.x *= 0.5
)");
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    CHECK(walked(linked, "walk_case", "Move") == trait("walk_case", "Tag"));
    CHECK_FALSE(walked(linked, "walk_case", "Count").has_value());
}

TEST_CASE("Walked storage: a fused reader walks a trait it reads stored", "[walked-storage][projection-fusion]") {
    const auto linked = link_program("fused", R"(module walk_case

use std.core
use std.render.sprites as sprites
use std.transform.flat as tf

asset Moss: texture = "moss.png"

template Plain():
    tf.WorldTransform
    sprites.Renderer:
        texture = Moss

rule Fill:
    on load:
        spawn Plain()
)");
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    CHECK(walked(linked, "std.render.sprites", "DrawSprites") == trait("std.render.sprites", "Renderer"));
}

TEST_CASE("Walked storage: a domain of projected traits only walks nothing", "[walked-storage]") {
    const auto linked = link_program("projected", R"(module walk_case

use std.core

trait Src:
    var x: float = 0.0

trait Copy:
    var x: float = 0.0

template Item():
    Src

rule Fill:
    on load:
        spawn Item()

rule Mirror:
    each: Src as s
    on tick:
        project Copy:
            x = s.x * 2.0

rule DrawCopies:
    each: Copy as c

    on render.vertex as v:
        v.world_position = v.corner * c.x

    on render.fragment as f:
        f.frag_color = f.tint
)");
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    CHECK_FALSE(walked(linked, "walk_case", "DrawCopies").has_value());
}

TEST_CASE("Walked storage: a test build that always sorts walks nothing", "[walked-storage]") {
    auto linked = link_program("always_sorted", kPlain);
    REQUIRE_FALSE(linked.has_errors());
    linked.program->always_sort_rows = true;
    CHECK_FALSE(walked(linked, "walk_case", "Move").has_value());
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
