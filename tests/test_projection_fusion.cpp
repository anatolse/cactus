// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "frontend/keep_inputs.hpp"
#include "frontend/projection_fusion.hpp"
#include "linked_program.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

using namespace cactus;
using cactus_test::LinkedProgram;
using cactus_test::ProgramPipeline;

namespace {

namespace fs = std::filesystem;

// Each item projects a copy of its source in `tick`, and Collect reads it back in `late_tick`.
const std::string kCopyProgram = R"(module fusion_case

use std.core

trait Board:
    let scale: float = 2.0

trait Src:
    var x: float = 0.0

trait Copy:
    var x: float = 0.0
    var y: float = 1.0

trait Out:
    var sum: float = 0.0
    var count: int = 0

trait Lit

entity Field:
    Board

template Item():
    Src
    Out
    Lit

rule Fill:
    on load:
        spawn Item()

rule Collect:
    each:
        Copy as c
        Out as o
    on late_tick:
        o.sum = c.x + c.y
)";

const std::string kMirror = R"(
rule Mirror:
    each: Src as s
    on tick:
        project Copy:
            x = s.x * 2.0
)";

LinkedProgram link_program(const std::string& name, const std::string& source) {
    const auto dir = fs::path(CACTUS_TEST_BINARY_DIR) / "projection_fusion" / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    const auto root = dir / "fusion_case.cactus";
    std::ofstream(root) << source;
    ProgramPipeline pipeline(dir / "build");
    return pipeline.link(root);
}

const FusionPlan* plan_for(const DecoratedProgram& program, const std::string& module, const std::string& trait) {
    return fusion_plan_of(program, make_symbol_id(SymbolKind::Trait, module, trait));
}

std::vector<std::string> reader_names(const FusionPlan& plan) {
    std::vector<std::string> names;
    for (const auto& reader : plan.readers) {
        names.push_back(make_canonical_id(reader.rule));
    }
    return names;
}

const FusionPlan* copy_plan(const std::string& name, const std::string& source) {
    static std::vector<LinkedProgram> kept;
    kept.push_back(link_program(name, source));
    const auto& linked = kept.back();
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    return plan_for(*linked.program, "fusion_case", "Copy");
}

const std::string kSprites = R"(module fusion_case

use std.core
use std.render.sprites as sprites
use std.render.textures as textures
use std.transform.flat as tf

asset Moss: texture = "moss.png"

trait Seen:
    var x: float = 0.0

template Plain():
    tf.WorldTransform
    Seen
    sprites.Renderer:
        texture = Moss

rule Fill:
    on load:
        spawn Plain()
)";

}  // namespace

TEST_CASE("Projection fusion: a plain copy of the row is fused into its reader", "[projection-fusion]") {
    const auto* plan = copy_plan("plain_copy", kCopyProgram + kMirror);
    REQUIRE(plan != nullptr);
    CHECK(plan->projector.rule == make_symbol_id(SymbolKind::Rule, "fusion_case", "Mirror"));
    CHECK(plan->selection == std::vector{make_symbol_id(SymbolKind::Trait, "fusion_case", "Src")});
    CHECK(plan->exclusion.empty());
    CHECK(reader_names(*plan) == std::vector<std::string>{"fusion_case.Collect"});
    REQUIRE(plan->statement != nullptr);
    CHECK(plan->statement->args.size() == 1);
}

TEST_CASE("Projection fusion: the plain pose and the plain color are fused into the sprite renderer",
          "[projection-fusion]") {
    auto linked = link_program("plain_picture", kSprites);
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    const auto* pose = plan_for(*linked.program, "std.transform.flat", "DrawnPose");
    REQUIRE(pose != nullptr);
    CHECK(pose->projector.rule == make_symbol_id(SymbolKind::Rule, "std.render.picture", "PlainPose"));
    CHECK(pose->exclusion == std::vector{make_symbol_id(SymbolKind::Trait, "std.render.picture", "PoseChange")});
    CHECK(std::ranges::contains(reader_names(*pose), "std.render.sprites.DrawSprites"));
    const auto* color = plan_for(*linked.program, "std.render.picture", "DrawnColor");
    REQUIRE(color != nullptr);
    CHECK(color->projector.rule == make_symbol_id(SymbolKind::Rule, "std.render.picture", "PlainColor"));
    CHECK(std::ranges::contains(reader_names(*color), "std.render.sprites.DrawSprites"));
}

TEST_CASE("Projection fusion: a game rule reading the drawn pose on its own row is a reader", "[projection-fusion]") {
    auto linked = link_program("game_reader", kSprites + R"(
rule Watch:
    each:
        tf.DrawnPose as pose
        Seen as seen
    on render:
        seen.x = pose.position.x
)");
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    const auto* pose = plan_for(*linked.program, "std.transform.flat", "DrawnPose");
    REQUIRE(pose != nullptr);
    CHECK(std::ranges::contains(reader_names(*pose), "fusion_case.Watch"));
    CHECK(std::ranges::contains(reader_names(*pose), "std.render.sprites.DrawSprites"));
}

TEST_CASE("Projection fusion: a filtered projector is not fused", "[projection-fusion]") {
    CHECK(copy_plan("filtered", kCopyProgram + R"(
rule Mirror:
    each: Src as s
    where: s.x > 1.0
    on tick:
        project Copy:
            x = s.x
)") == nullptr);
}

TEST_CASE("Projection fusion: a projector that reads another entity is not fused", "[projection-fusion]") {
    CHECK(copy_plan("cross_entity", kCopyProgram + R"(
rule Mirror:
    each: Src as s
    on tick:
        project Copy:
            x = s.x * Field[Board].scale
)") == nullptr);
}

TEST_CASE("Projection fusion: two overlapping projectors are not fused", "[projection-fusion]") {
    CHECK(copy_plan("overlapping", kCopyProgram + kMirror + R"(
rule MirrorLit:
    each:
        Src as s
        Lit
    after: Mirror
    on tick:
        project Copy:
            x = s.x
)") == nullptr);
}

TEST_CASE("Projection fusion: a reader that excludes the trait keeps it stored", "[projection-fusion]") {
    CHECK(copy_plan("without_reader", kCopyProgram + kMirror + R"(
rule Missing:
    each: Out as o
    without: Copy
    on late_tick:
        o.sum = 1.0
)") == nullptr);
}

TEST_CASE("Projection fusion: a native call that visits the trait keeps it stored", "[projection-fusion]") {
    auto linked = link_program("native_visit", kCopyProgram + kMirror);
    REQUIRE_FALSE(linked.has_errors());
    auto program    = std::move(*linked.program);
    const auto copy = make_symbol_id(SymbolKind::Trait, "fusion_case", "Copy");
    REQUIRE(fusion_plan_of(program, copy) != nullptr);

    for (auto& handler : program.execution_graph.handlers) {
        if (handler.identity.rule.local_name == "Collect") {
            handler.contract.observed_membership.insert(copy);
        }
    }
    program.fusable.clear();
    plan_projection_fusion(program);
    CHECK(fusion_plan_of(program, copy) == nullptr);
}

TEST_CASE("Projection fusion: a writer of the projector's source between projector and reader keeps it stored",
          "[projection-fusion]") {
    CHECK(copy_plan("window_writer", kCopyProgram + kMirror + R"(
rule Bump:
    each: Src as s
    on late_tick:
        s.x = 3.0
)") == nullptr);
}

// The world digest at the frame's end observes the projection too.
TEST_CASE("Projection fusion: a writer of the projector's source after its last reader keeps it stored",
          "[projection-fusion]") {
    CHECK(copy_plan("late_writer", kCopyProgram + kMirror + R"(
rule Bump:
    each: Src as s
    on render:
        s.x = 3.0
)") == nullptr);
}

TEST_CASE("Projection fusion: a reader that runs before the projector keeps it stored", "[projection-fusion]") {
    CHECK(copy_plan("reader_first", kCopyProgram + R"(
rule Mirror:
    each: Src as s
    on render:
        project Copy:
            x = s.x
)") == nullptr);
}

TEST_CASE("Projection fusion: a projector in a phase that may run zero or many times keeps it stored",
          "[projection-fusion]") {
    CHECK(copy_plan("fixed_tick", kCopyProgram + R"(
rule Mirror:
    each: Src as s
    on fixed_tick:
        project Copy:
            x = s.x
)") == nullptr);
}

TEST_CASE("Projection fusion: every projected trait has its projectors' phase", "[projection-fusion]") {
    const auto linked = link_program("projection_phase", kCopyProgram + kMirror);
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    const auto& phases = linked.program->projection_phase;
    REQUIRE(phases.contains(make_symbol_id(SymbolKind::Trait, "fusion_case", "Copy")));
    CHECK(phases.at(make_symbol_id(SymbolKind::Trait, "fusion_case", "Copy")) ==
          make_symbol_id(SymbolKind::Phase, "std.core", "tick"));
    CHECK_FALSE(phases.contains(make_symbol_id(SymbolKind::Trait, "fusion_case", "Src")));
}

TEST_CASE("Projection fusion: a reader runs every activation when a user extern rule writes the source", "[projection-fusion]") {
    const auto linked = link_program("extern_source", kCopyProgram + kMirror + R"(
extern rule Move:
    each: Src
    on input:
        writes:
            Src
)");
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    const auto& program = *linked.program;
    REQUIRE(plan_for(program, "fusion_case", "Copy") != nullptr);

    const auto lookups = handler_lookups(program, [](const SymbolId&) { return nullptr; });
    const auto collect = make_symbol_id(SymbolKind::Rule, "fusion_case", "Collect");
    const auto& nodes  = program.execution_graph.handlers;
    const auto handler = std::ranges::find(nodes, collect, [](const HandlerNode& node) { return node.identity.rule; });
    REQUIRE(handler != nodes.end());
    const auto rules = rules_by_id(program.ast);

    const auto level = classify_phase_handler(*handler, rules.at(collect), lookups);
    REQUIRE(level.has_value());
    CHECK(level->level == HandlerLevel::EveryActivation);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
