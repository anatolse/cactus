// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "linked_program.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>
#include <vector>

using namespace cactus;
using cactus_test::LinkedProgram;

namespace {

namespace fs = std::filesystem;

const std::string kBase = R"(module clock_case

use std.core

trait Src:
    var x: float = 0.0

trait Lit:
    var level: int = 0

event Hit

template Item():
    Src

rule Fill:
    on load:
        spawn Item()
)";

const std::string kShine = R"(
rule Shine:
    each: Src
    on tick:
        project Lit:
            level = 1
)";

LinkedProgram link_program(const std::string& name, const std::string& source) {
    return cactus_test::link_sources(
        fs::path(CACTUS_TEST_BINARY_DIR) / "projection_rules" / name, {{"clock_case", source}}, "clock_case");
}

SymbolId trait_id(const std::string& name) {
    return make_symbol_id(SymbolKind::Trait, "clock_case", name);
}

SymbolId phase_id(const std::string& name) {
    return make_symbol_id(SymbolKind::Phase, "std.core", name);
}

// The text of every error that names `trait`, or empty.
std::string error_naming(const LinkedProgram& linked, const std::string& trait) {
    std::string found;
    for (const auto& diagnostic : linked.diagnostics) {
        if (diagnostic.level == DiagnosticLevel::Error && diagnostic.message.contains(trait)) {
            found += diagnostic.message;
        }
    }
    return found;
}

// Whether `before` has a schedule edge to `after`, by canonical rule name.
bool runs_before(const LinkedProgram& linked, const std::string& before, const std::string& after) {
    return std::ranges::any_of(linked.program->execution_graph.schedule_edges, [&](const ScheduleEdge& edge) {
        return make_canonical_id(edge.before.rule) == before && make_canonical_id(edge.after.rule) == after;
    });
}

std::string tint_program(bool flat_entity) {
    return std::string{
               "module clock_case\n"
               "use std.core\n"
               "use std.transform.flat as tf\n"
               "use std.transform.volume as tv\n"
               "use std.render.effects as effects\n"
               "use std.render.effects.flat as flat_fx\n"
               "use std.render.effects.volume as volume_fx\n"
               "entity Solid:\n"
               "    tv.WorldTransform\n"} +
           (flat_entity ? "entity Card:\n    tf.WorldTransform\n" : "") +
           "template Fade():\n"
           "    effects.Effect\n"
           "    effects.Tint\n"
           "rule Start:\n"
           "    on load:\n"
           "        let solid = spawn Fade()\n"
           "        add volume_fx.Affects(solid, Solid)\n" +
           (flat_entity ? "        let card = spawn Fade()\n        add flat_fx.Affects(card, Card)\n" : "");
}

}  // namespace

// ── One phase per projected trait ───────────────────────────────────────────

TEST_CASE("Projection rules: projectors on two phases are rejected", "[projection-rules][phase]") {
    const auto linked = link_program("two_phases", kBase + kShine + R"(
rule Glow:
    each: Src
    on input:
        project Lit:
            level = 2
)");
    INFO(linked.describe());
    const auto error = error_naming(linked, "clock_case.Lit");
    CHECK(error.contains("clock_case.Shine/on std.core.tick"));
    CHECK(error.contains("clock_case.Glow/on std.core.input"));
}

TEST_CASE("Projection rules: an event projector on one phase is accepted", "[projection-rules][phase]") {
    const auto linked = link_program("event_one_phase", kBase + R"(
rule Fire:
    each: Src
    on tick:
        emit Hit

rule Flash:
    each: Src
    on Hit:
        project Lit:
            level = 3
)");
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    const auto& phases = linked.program->projection_phase;
    REQUIRE(phases.contains(trait_id("Lit")));
    CHECK(phases.at(trait_id("Lit")) == phase_id("tick"));
}

TEST_CASE("Projection rules: one projector reached from two clocks shows both paths", "[projection-rules][phase]") {
    const auto linked = link_program("two_paths", kBase + R"(
rule Fire:
    each: Src
    on tick:
        emit Hit

rule Press:
    each: Src
    on input:
        emit Hit

rule Flash:
    each: Src
    on Hit:
        project Lit:
            level = 3
)");
    INFO(linked.describe());
    const auto error = error_naming(linked, "clock_case.Lit");
    CHECK(error.contains("clock_case.Fire/on std.core.tick -> clock_case.Flash/on clock_case.Hit"));
    CHECK(error.contains("clock_case.Press/on std.core.input -> clock_case.Flash/on clock_case.Hit"));
}

TEST_CASE("Projection rules: a delayed path keeps the producing clock", "[projection-rules][phase]") {
    const auto linked = link_program("delayed_path", kBase + R"(
trait Echo:
    var left: int = 2

entity Bell:
    Echo

rule Fire:
    each: Src
    on tick:
        emit Hit

rule Ring:
    each: Echo as echo
    on Hit:
        if echo.left > 0:
            echo.left -= 1
            emit Hit
        project Lit to self:
            level = 4
)");
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    REQUIRE(linked.program->projection_phase.contains(trait_id("Lit")));
    CHECK(linked.program->projection_phase.at(trait_id("Lit")) == phase_id("tick"));
}

TEST_CASE("Projection rules: a projector reached from load is rejected", "[projection-rules][phase]") {
    const auto linked = link_program("from_load", kBase + R"(
rule Start:
    each: Src
    on load:
        project Lit:
            level = 5
)");
    INFO(linked.describe());
    const auto error = error_naming(linked, "clock_case.Lit");
    CHECK(error.contains("clock_case.Start/on std.core.load"));
    CHECK(error.contains("no phase"));
}

TEST_CASE("Projection rules: an extern projector on another phase is rejected", "[projection-rules][phase]") {
    const auto linked = link_program("extern_phase", kBase + kShine + R"(
extern rule Shade:
    each:
        Src
        Lit
    on render:
        projects:
            Lit
)");
    INFO(linked.describe());
    const auto error = error_naming(linked, "clock_case.Lit");
    CHECK(error.contains("clock_case.Shine/on std.core.tick"));
    CHECK(error.contains("clock_case.Shade/on std.core.render"));
}

// ── A projected trait is never stored ───────────────────────────────────────

TEST_CASE("Projection rules: every other writer of a projected trait is rejected", "[projection-rules][storage]") {
    struct Case {
        const char* name;
        std::string extra;
        const char* site;
    };
    const std::vector<Case> cases{
        {.name  = "template",
         .extra = "\ntemplate Lamp():\n    Src\n    Lit\n\nentity Post from Lamp()\n",
         .site  = "clock_case.Lamp"},
        {.name = "entity", .extra = "\nentity Post:\n    Src\n    Lit\n", .site = "clock_case.Post"},
        {.name  = "add",
         .extra = "\nrule Give:\n    each: Src\n    on late_tick:\n        add Lit\n",
         .site  = "clock_case.Give"},
        {.name  = "field_write",
         .extra = "\nrule Bump:\n    each: Lit as l\n    on late_tick:\n        l.level = 2\n",
         .site  = "clock_case.Bump"},
        {.name  = "remove",
         .extra = "\nrule Drop:\n    each: Lit\n    on late_tick:\n        remove Lit\n",
         .site  = "clock_case.Drop"},
        {.name  = "extern_writes",
         .extra = "\nextern rule Poke:\n    each: Src\n    on late_tick:\n        writes:\n            Lit\n",
         .site  = "clock_case.Poke"},
        {.name  = "extern_commands",
         .extra = "\nextern rule Stamp:\n    each: Src\n    on late_tick:\n        commands:\n            remove Lit\n",
         .site  = "clock_case.Stamp"},
    };
    for (const auto& test : cases) {
        INFO(test.name);
        const auto linked = link_program(std::string("stored_") + test.name, kBase + kShine + test.extra);
        INFO(linked.describe());
        const auto error = error_naming(linked, "clock_case.Lit");
        CHECK(error.contains(test.site));
        CHECK(error.contains("clock_case.Shine/on std.core.tick"));
    }
}

TEST_CASE("Projection rules: a trait the runtime creates cannot be projected", "[projection-rules][storage]") {
    auto source = kBase + R"(
rule Caption:
    each: Src
    on render:
        project rtext.ScreenLabel:
            text = "a"
            position = vec2(0.0, 0.0)
)";
    source.replace(source.find("use std.core\n"), std::string("use std.core\n").size(),
                   "use std.core\nuse std.render.text as rtext\n");
    const auto linked = link_program("stored_native", source);
    INFO(linked.describe());
    const auto error = error_naming(linked, "std.render.text.ScreenLabel");
    CHECK(error.contains("the runtime creates it"));
    CHECK(error.contains("clock_case.Caption/on std.core.render"));
}

// The keep and `single` checks report at the rule and at the `project` statement.
TEST_CASE("Projection rules: a kept projected trait is rejected", "[projection-rules][storage]") {
    const auto linked = link_program("stored_keep", kBase + kShine + R"(
rule Hold:
    each: Src as s
    where:
        s.x > 1.0
    keep Lit
)");
    CHECK(linked.describe().contains("'Lit' is kept by rule 'Hold'; rule 'Shine' can't change it"));
}

TEST_CASE("Projection rules: a single projected trait is rejected", "[projection-rules][storage]") {
    auto source = kBase + kShine;
    source.replace(source.find("trait Lit:"), std::string("trait Lit:").size(), "single trait Lit:");
    const auto linked = link_program("stored_single", source);
    CHECK(linked.describe().contains("single trait 'Lit' can't be projected"));
}

TEST_CASE("Projection rules: set of a projected trait has its own error", "[projection-rules][storage]") {
    const auto linked = link_program("stored_set", kBase + kShine + R"(
rule Patch:
    each: Src
    on late_tick:
        set Lit on self:
            level = 3
)");
    INFO(linked.describe());
    const auto error = error_naming(linked, "clock_case.Lit");
    CHECK(error.contains("`set`"));
    CHECK(error.contains("clock_case.Patch"));
    CHECK(error.contains("clock_case.Shine/on std.core.tick"));
}

// ── Determinate observations ────────────────────────────────────────────────

TEST_CASE("Projection rules: unordered projectors of one key are rejected", "[projection-rules][conflict]") {
    const auto linked = link_program("competing", kBase + kShine + R"(
rule Dim:
    each: Src
    on tick:
        project Lit:
            level = 2
)");
    INFO(linked.describe());
    const auto error = error_naming(linked, "clock_case.Lit");
    CHECK(error.contains("clock_case.Shine/on std.core.tick"));
    CHECK(error.contains("clock_case.Dim/on std.core.tick"));
}

TEST_CASE("Projection rules: ordered projectors of one key are accepted", "[projection-rules][conflict]") {
    const auto linked = link_program("ordered", kBase + kShine + R"(
rule Dim:
    each: Src
    after:
        Shine
    on tick:
        project Lit:
            level = 2
)");
    INFO(linked.describe());
    CHECK_FALSE(linked.has_errors());
}

TEST_CASE("Projection rules: projectors on provably disjoint rows are accepted", "[projection-rules][conflict]") {
    const auto linked = link_program("disjoint", kBase + R"(
trait Red
trait Blue

template RedItem():
    Red

template BlueItem():
    Blue

rule Paint:
    after:
        Fill
    on load:
        spawn RedItem()
        spawn BlueItem()

rule Warm:
    each: Red
    on tick:
        project Lit:
            level = 1

rule Cool:
    each: Blue
    on tick:
        project Lit:
            level = 2
)");
    INFO(linked.describe());
    CHECK_FALSE(linked.has_errors());
}

TEST_CASE("Projection rules: a projection onto another entity keeps the conflict", "[projection-rules][conflict]") {
    const auto linked = link_program("cross_entity", kBase + R"(
trait Red
trait Blue

template RedItem():
    Red

entity Probe:
    Blue

rule Paint:
    after:
        Fill
    on load:
        spawn RedItem()

rule Warm:
    each: Blue
    on tick:
        project Lit:
            level = 1

rule Reach:
    each: Red
    on tick:
        project Lit to Probe:
            level = 2
)");
    INFO(linked.describe());
    const auto error = error_naming(linked, "clock_case.Lit");
    CHECK(error.contains("clock_case.Warm/on std.core.tick"));
    CHECK(error.contains("clock_case.Reach/on std.core.tick"));
}
TEST_CASE("Projection rules: flat and volume effect folds of one channel need no order",
          "[projection-rules][conflict]") {
    for (const bool flat_entity : {true, false}) {
        const auto linked = link_program(flat_entity ? "tint_both" : "tint_volume", tint_program(flat_entity));
        INFO(linked.describe());
        CHECK_FALSE(linked.has_errors());
        REQUIRE(linked.program.has_value());
        CHECK_FALSE(runs_before(linked, "std.render.effects.flat.FoldTint", "std.render.effects.volume.FoldTint"));
        CHECK_FALSE(runs_before(linked, "std.render.effects.volume.FoldTint", "std.render.effects.flat.FoldTint"));
    }
}

TEST_CASE("Projection rules: a game rule runs before a stdlib fold of the same field", "[projection-rules][conflict]") {
    const std::string kNudge = R"(module clock_case

use std.core
use std.transform.flat as tf
use std.render.layers as layers
use std.render.picture as picture
use std.render.effects as effects
use std.render.effects.flat as fx

entity Card:
    tf.WorldTransform

template Jolt():
    effects.Effect
    fx.Shift
    fx.Scale

rule Start:
    on load:
        let jolt = spawn Jolt()
        add fx.Affects(jolt, Card)

rule Nudge:
    each: tf.WorldTransform
)";
    const std::string kBody  = R"(    on render:
        project picture.PoseChange:
            shift = vec2(1.0, 0.0)
)";
    const auto outside       = link_program("beside_group", kNudge + kBody);
    INFO(outside.describe());
    CHECK_FALSE(outside.has_errors());
    REQUIRE(outside.program.has_value());
    CHECK(runs_before(outside, "clock_case.Nudge", "std.render.effects.flat.FoldShift"));
    CHECK_FALSE(runs_before(outside, "std.render.effects.flat.FoldShift", "std.render.effects.flat.FoldScale"));
    CHECK_FALSE(runs_before(outside, "std.render.effects.flat.FoldScale", "std.render.effects.flat.FoldShift"));

    const auto inside = link_program("inside_group", kNudge + "    group: layers.picture\n" + kBody);
    INFO(inside.describe());
    CHECK(error_naming(inside, "PoseChange.shift").contains("clock_case.Nudge/on std.core.render"));
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access)
