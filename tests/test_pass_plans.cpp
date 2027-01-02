// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "backends/cpp-entt/cpp_entt_codegen.hpp"
#include "backends/cpp-entt/pass_plan.hpp"
#include "common/codegen_error.hpp"
#include "frontend/keep_inputs.hpp"
#include "frontend/parallel_batches.hpp"
#include "frontend/projection_fusion.hpp"
#include "linked_program.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

using namespace cactus;
using cactus_test::LinkedProgram;
using cactus_test::ProgramPipeline;

namespace {

namespace fs = std::filesystem;

// One combination of the backend's pass shapes, and a rule that has it.
struct PlanCase {
    std::string file;  // under the source root
    std::string rule;
    PassRows rows;
    JoinMethod join;
    PassSink sink;
};

const LinkedProgram& linked(const fs::path& root) {
    static std::map<fs::path, LinkedProgram> programs;
    auto found = programs.find(root);
    if (found == programs.end()) {
        ProgramPipeline pipeline(fs::path(CACTUS_TEST_BINARY_DIR) / "pass_plans" / "build" / root.stem());
        found = programs.emplace(root, pipeline.link(root)).first;
    }
    INFO(found->second.describe());
    REQUIRE_FALSE(found->second.has_errors());
    return found->second;
}

fs::path write_source(const std::string& name, const std::string& source) {
    const auto dir = fs::path(CACTUS_TEST_BINARY_DIR) / "pass_plans" / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    const auto root = dir / (name + ".cactus");
    std::ofstream(root) << source;
    return root;
}

// The plan of the one handler of `rule`.
PassPlan plan_of(const LinkedProgram& program, const std::string& rule) {
    const auto& decorated = *program.program;
    const auto handler    = std::ranges::find_if(decorated.execution_graph.handlers, [&](const HandlerNode& node) {
        return node.identity.rule.local_name == rule;
    });
    REQUIRE(handler != decorated.execution_graph.handlers.end());
    const auto rules = rules_by_id(program.ast.get());
    const auto node  = rules.find(handler->identity.rule);
    REQUIRE(node != rules.end());
    const auto event = std::ranges::find_if(node->second->handlers, [&](const EventHandlerNode& candidate) {
        return candidate.resolved_trigger.has_value() && *candidate.resolved_trigger == handler->identity.trigger;
    });
    REQUIRE(event != node->second->handlers.end());
    return plan_pass(*node->second, *event, &handler->contract, decorated);
}

// The rows of drawing rule `rule`.
PassPlan drawn_plan_of(const LinkedProgram& program, const std::string& rule) {
    const auto rules = rules_by_id(program.ast.get());
    const auto node  = std::ranges::find_if(rules, [&](const auto& entry) { return entry.first.local_name == rule; });
    REQUIRE(node != rules.end());
    return plan_drawn_rows(*node->second, *program.program);
}

const fs::path& maintained_rows_fixture() {
    static const auto path = fs::path(CACTUS_TEST_SOURCE_DIR) / "tests" / "fixtures" / "maintained_rows_runtime.cactus";
    return path;
}

}  // namespace

TEST_CASE("Pass plans: a pair rule ordered by key permutes no storage", "[pass-plans][permuted-storages]") {
    const auto& program = linked(maintained_rows_fixture());
    for (const auto* rule : {"DrawBoard", "DrawEither"}) {
        INFO(rule);
        CHECK(drawn_plan_of(program, rule).rows == PassRows::StorageWalk);
    }
}

TEST_CASE("Pass plans: a fixed-end relation test holds the rows it admits", "[pass-plans][held-rows]") {
    const auto& program = linked(maintained_rows_fixture());
    const auto drawn    = drawn_plan_of(program, "DrawSeen");
    CHECK(drawn.rows == PassRows::Maintained);
    REQUIRE(drawn.held.has_value());
    CHECK(drawn.held->fixed_from);
    CHECK(drawn.held->test->relation.local_name == "Seen");
    CHECK(method_text(drawn) == "held rows");
    const auto handler = plan_of(program, "CountMarks");
    CHECK(handler.rows == PassRows::Maintained);
    REQUIRE(handler.held.has_value());
    CHECK(handler.held->test->relation.local_name == "Marked");
}

namespace {

const std::string kHeldShapes = R"(module plan_held_shapes

use std.core

trait Tile:
    var level: int = 0
    let layer: int = 0

trait Viewer:
    let target: entity_id

trait Proj:
    var value: int = 0

relation Seen:
    from: Viewer
    to: Tile

entity Player:
    Viewer:
        target = Player

entity Home:
    Tile

rule ToEnd:
    each: Viewer as viewer
    where: Seen(self, viewer.target)
    on tick:
        let x = 1

rule FromRow:
    each: Tile as tile
    where: Seen(Player, self)
    on tick:
        tile.level += 1

rule Either:
    each: Tile as tile
    where: Seen(Player, self) or tile.layer == 2
    on tick:
        tile.level += 1

rule Negated:
    each: Tile as tile
    where: not Seen(Player, self)
    on tick:
        tile.level += 1

rule Ordered:
    each: Tile as tile
    order by: tile.layer asc
    where: Seen(Player, self)
    on tick:
        tile.level += 1

rule Limited:
    each: Tile as tile
    where: Seen(Player, self)
    limit: 3
    on tick:
        tile.level += 1

rule Reversed:
    each: Viewer as viewer
    where: Seen(self, Player)
    on tick:
        let x = 1
)";

}  // namespace

TEST_CASE("Pass plans: only a top-level fixed-end relation test holds rows", "[pass-plans][held-rows]") {
    const auto& program = linked(write_source("plan_held_shapes", kHeldShapes));
    CHECK(plan_of(program, "FromRow").rows == PassRows::Maintained);
    const auto reversed = plan_of(program, "Reversed");
    CHECK(reversed.rows == PassRows::Maintained);
    REQUIRE(reversed.held.has_value());
    CHECK_FALSE(reversed.held->fixed_from);
    for (const auto* rule : {"ToEnd", "Either", "Negated", "Ordered", "Limited"}) {
        INFO(rule);
        const auto plan = plan_of(program, rule);
        CHECK(plan.rows != PassRows::Maintained);
        CHECK_FALSE(plan.held.has_value());
    }
}

TEST_CASE("Pass plans: each supported combination is planned from the facts", "[pass-plans]") {
    const auto entry = GENERATE(values<PlanCase>({
        {"examples/carriers_and_cells.cactus", "Tour", PassRows::Cells, JoinMethod::None, PassSink::Body},
        {"tests/fixtures/perf/perf_dimension_spread.cactus", "Spread", PassRows::Cells, JoinMethod::None, PassSink::Reduce},
        {"tests/fixtures/perf/perf_own_projection.cactus", "Step", PassRows::CreationView, JoinMethod::None, PassSink::Body},
        {"tests/fixtures/cost_report/level_before/levels.cactus", "LowFact", PassRows::CreationView, JoinMethod::None,
         PassSink::Keep},
        {"tests/fixtures/team_score_reduce_runtime.cactus", "RecountAll", PassRows::CreationView, JoinMethod::None,
         PassSink::Reduce},
        {"tests/fixtures/projection_rows/projection_rows.cactus", "Bare", PassRows::EntityScan, JoinMethod::None,
         PassSink::Body},
        {"tests/fixtures/perf/perf_projected_read.cactus", "Collect", PassRows::Fused, JoinMethod::None, PassSink::Body},
        {"tests/fixtures/perf/perf_semi_join.cactus", "AssignWork", PassRows::JoinedRows, JoinMethod::RowJoin,
         PassSink::Body},
        {"tests/fixtures/perf/perf_row_join.cactus", "TerritoryLinks", PassRows::JoinedRows, JoinMethod::RowJoin,
         PassSink::KeepRelation},
        {"tests/fixtures/accumulation_commit_round.cactus", "Drain", PassRows::Lifecycle, JoinMethod::None, PassSink::Body},
        {"examples/neighbor_joins.cactus", "ReportNeighbors", PassRows::PairSnapshots, JoinMethod::DenseIndex,
         PassSink::Body},
        {"tests/fixtures/perf/perf_static_keep.cactus", "NeighborLinks", PassRows::PairSnapshots, JoinMethod::DenseIndex,
         PassSink::KeepRelation},
        {"examples/product_and_color_reducers.cactus", "ApplyEffects", PassRows::PairSnapshots, JoinMethod::DenseIndex,
         PassSink::Reduce},
        {"examples/grid_region_joins.cactus", "BoxPairs", PassRows::PairSnapshots, JoinMethod::GridRegion, PassSink::Body},
        {"tests/fixtures/perf/perf_grid_region.cactus", "SenseCells", PassRows::PairSnapshots, JoinMethod::GridRegion,
         PassSink::KeepRelation},
        {"tests/fixtures/keep_evaluation_runtime.cactus", "ProbeCounts", PassRows::PairSnapshots, JoinMethod::GridRegion,
         PassSink::Reduce},
        {"tests/fixtures/cost_report/handlers.cactus", "Copy", PassRows::PairSnapshots, JoinMethod::HashedIndex,
         PassSink::Body},
        {"tests/fixtures/perf/perf_incremental_keep.cactus", "NearPosts", PassRows::PairSnapshots,
         JoinMethod::HashedIndex, PassSink::KeepRelation},
        {"tests/fixtures/perf/perf_effect_folds.cactus", "Fold", PassRows::PairSnapshots, JoinMethod::HashedIndex,
         PassSink::Reduce},
        {"tests/fixtures/perf/perf_equality_reduce.cactus", "WalkableTiles", PassRows::PairSnapshots,
         JoinMethod::Identity, PassSink::Reduce},
        {"tests/fixtures/perf/perf_projected_fold.cactus", "Place", PassRows::PairSnapshots, JoinMethod::PrefixFold,
         PassSink::Reduce},
        {"tests/fixtures/perf/perf_prefix_fold.cactus", "Place", PassRows::PairSnapshots, JoinMethod::SiblingFold,
         PassSink::Reduce},
        {"tests/fixtures/cli_diagnostics/one_warning.cactus", "P", PassRows::PairSnapshots, JoinMethod::NestedLoop,
         PassSink::Body},
        {"examples/keep_chains.cactus", "HeldFact", PassRows::PairSnapshots, JoinMethod::NestedLoop,
         PassSink::KeepRelation},
        {"tests/fixtures/perf/perf_every_frame.cactus", "Total", PassRows::PairSnapshots, JoinMethod::NestedLoop,
         PassSink::Reduce},
        {"tests/fixtures/cli_diagnostics/relation_rows.cactus", "Follow", PassRows::PairSnapshots,
         JoinMethod::RelationRows, PassSink::Body},
        {"examples/relation_row_joins.cactus", "KeepLocations", PassRows::PairSnapshots, JoinMethod::RelationRows,
         PassSink::KeepRelation},
        {"tests/fixtures/perf/perf_union_fold.cactus", "ConnectedTiles", PassRows::PairSnapshots,
         JoinMethod::RelationRows, PassSink::Reduce},
        {"tests/fixtures/spatial_join_tuples_runtime.cactus", "DetectOverlap", PassRows::PairSnapshots, JoinMethod::Sap,
         PassSink::Body},
        {"tests/fixtures/cross_domain_spatial_join_runtime.cactus", "DetectAccelerated", PassRows::PairSnapshots,
         JoinMethod::StaticStore, PassSink::Body},
        {"examples/relations.cactus", "WalkLinks", PassRows::PairSnapshots, JoinMethod::StaticStore,
         PassSink::KeepRelation},
        {"examples/collider_sweep_queries.cactus", "SweepShots", PassRows::PairSnapshots, JoinMethod::StaticStore,
         PassSink::Reduce},
        {"examples/relation_row_joins.cactus", "UnionPairs", PassRows::PairSnapshots, JoinMethod::Union, PassSink::Body},
        {"examples/relations.cactus", "PassableLinks", PassRows::PairSnapshots, JoinMethod::Union, PassSink::KeepRelation},
        {"tests/fixtures/keep_evaluation_runtime.cactus", "ReachCounts", PassRows::PairSnapshots, JoinMethod::Union,
         PassSink::Reduce},
        {"examples/relation_end_reads.cactus", "Light", PassRows::RelationRows, JoinMethod::RowEndLookup, PassSink::Body},
        {"examples/relation_row_projection.cactus", "MixedEdges", PassRows::RelationRows, JoinMethod::RowEndLookup,
         PassSink::KeepRelation},
        {"examples/relation_end_reads.cactus", "Notice", PassRows::RelationRows, JoinMethod::RowScan, PassSink::Body},
        {"tests/fixtures/incremental_keep_runtime.cactus", "KeepSource", PassRows::RelationRows, JoinMethod::RowScan,
         PassSink::KeepRelation},
        {"tests/fixtures/cli_diagnostics/multiplying_cycle.cactus", "Knocker", PassRows::Selectionless, JoinMethod::None,
         PassSink::Body},
        {"tests/fixtures/order_by_total_runtime.cactus", "Descending", PassRows::Sorted, JoinMethod::None, PassSink::Body},
        {"tests/fixtures/projection_rows/projection_rows.cactus", "Sorted", PassRows::SortedSnapshot, JoinMethod::None,
         PassSink::Body},
        {"tests/fixtures/cli_diagnostics/no_warning.cactus", "Cull", PassRows::StorageWalk, JoinMethod::None,
         PassSink::Body},
        {"tests/fixtures/cli_diagnostics/container_add_cross_module/grid.cactus", "Grow", PassRows::View,
         JoinMethod::None, PassSink::Body},
    }));
    INFO(entry.file << " " << entry.rule);
    const auto plan = plan_of(linked(fs::path(CACTUS_TEST_SOURCE_DIR) / entry.file), entry.rule);
    CHECK(plan.rows == entry.rows);
    CHECK(plan.join == entry.join);
    CHECK(plan.sink == entry.sink);
    CHECK(plan.spatial.has_value() == (entry.join == JoinMethod::StaticStore));
    const bool equality = entry.join == JoinMethod::DenseIndex || entry.join == JoinMethod::HashedIndex ||
                          entry.join == JoinMethod::Identity || entry.join == JoinMethod::PrefixFold ||
                          entry.join == JoinMethod::SiblingFold;
    CHECK(plan.equality.has_value() == equality);
    CHECK((plan.pair_plan != nullptr) == (entry.join == JoinMethod::RelationRows || entry.join == JoinMethod::Union));
    CHECK(plan.walked.has_value() == (entry.rows == PassRows::StorageWalk));
}

namespace {

const std::string kIdentity = R"(module plan_identity

use std.core

trait Target:
    let who: entity_id

trait Mark:
    var hits: int = 0

relation Aimed:
    from: Target
    to: Mark

group links:
    phase: fixed_tick

entity Goal:
    Mark

entity Shooter:
    Target:
        who = Goal

rule Hit:
    pairs:
        a: Target
        b: Mark
    where: b == a[Target].who
    on fixed_tick:
        let x = 1

rule Aim:
    pairs:
        a: Target
        b: Mark
    group: links
    where: b == a[Target].who
    keep Aimed(a, b)
)";

struct FoldCase {
    std::string name;
    std::string where;
    std::string reducer;
    JoinMethod join;
    std::string trigger = "on tick:";
    std::string traits  = "Unit";
};

std::string fold_source(const FoldCase& fold) {
    return "module " + fold.name + R"(

use std.core

event Ask

trait Unit:
    let lane: int = 0
    let rank: int = 0
    let weight: float = 1.0
    let boss: entity_id
    var total: float = 0.0

entity Boss:
    Unit:
        boss = Boss
    children:
        entity Aide:
            Unit:
                boss = Boss

rule Call:
    on load:
        emit Ask

rule Fold:
    pairs:
        item: )" + fold.traits +
           "\n        other: " + fold.traits + R"(
    where:
        )" + fold.where +
           "\n    reduce per item:\n        n = " + fold.reducer + "\n    " + fold.trigger +
           "\n        item[Unit].total = float(n)\n";
}

}  // namespace

TEST_CASE("Pass plans: a fold over older matches runs in one walk when its clauses allow it",
          "[pass-plans][prefix-fold]") {
    const std::string lane = "\n        other[Unit].lane == item[Unit].lane";
    const std::vector<FoldCase> folds{
        {.name = "fold_lane", .where = "older(other, item)" + lane, .reducer = "count()", .join = JoinMethod::PrefixFold},
        {.name = "fold_no_key", .where = "older(other, item)", .reducer = "count()", .join = JoinMethod::PrefixFold},
        {.name    = "fold_filters",
         .where   = "older(other, item) and item[Unit].rank > 1\n        other[Unit].rank > 2",
         .reducer = "count()",
         .join    = JoinMethod::PrefixFold},
        {.name    = "fold_older_product",
         .where   = "older(other, item)",
         .reducer = "product(other[Unit].weight)",
         .join    = JoinMethod::PrefixFold},
        {.name    = "fold_newer_sum",
         .where   = "older(item, other)",
         .reducer = "sum(other[Unit].weight)",
         .join    = JoinMethod::PrefixFold},
        {.name    = "fold_newer_int_product",
         .where   = "older(item, other)",
         .reducer = "product(other[Unit].rank)",
         .join    = JoinMethod::PrefixFold},
        {.name    = "fold_newer_product",
         .where   = "older(item, other)" + lane,
         .reducer = "product(other[Unit].weight)",
         .join    = JoinMethod::HashedIndex},
        {.name    = "fold_both",
         .where   = "older(other, item)" + lane + "\n        other[Unit].rank < item[Unit].rank",
         .reducer = "count()",
         .join    = JoinMethod::HashedIndex},
        {.name    = "fold_item_input",
         .where   = "older(other, item)",
         .reducer = "sum(item[Unit].rank)",
         .join    = JoinMethod::NestedLoop},
        {.name    = "fold_twice",
         .where   = "older(other, item)\n        older(item, other)",
         .reducer = "count()",
         .join    = JoinMethod::NestedLoop},
        {.name    = "fold_negated",
         .where   = "not older(other, item)",
         .reducer = "count()",
         .join    = JoinMethod::NestedLoop},
        {.name    = "fold_either",
         .where   = "older(other, item) or other[Unit].rank > 2",
         .reducer = "count()",
         .join    = JoinMethod::NestedLoop},
        {.name    = "fold_identity",
         .where   = "older(other, item)\n        other == item[Unit].boss",
         .reducer = "count()",
         .join    = JoinMethod::Identity},
        {.name    = "fold_parent_and_lane",
         .where   = "older(other, item)\n        other[Parent].parent == item[Parent].parent" + lane,
         .reducer = "count()",
         .join    = JoinMethod::PrefixFold,
         .traits  = "Unit, Parent"},
        {.name    = "fold_sibling_newer",
         .where   = "older(item, other)\n        item[Parent].parent == other[Parent].parent",
         .reducer = "count()",
         .join    = JoinMethod::SiblingFold,
         .traits  = "Unit, Parent"},
        {.name    = "fold_event",
         .where   = "older(other, item)",
         .reducer = "count()",
         .join    = JoinMethod::NestedLoop,
         .trigger = "on Ask:"},
    };
    for (const auto& fold : folds) {
        INFO(fold.name);
        const auto& program = linked(write_source(fold.name, fold_source(fold)));
        CHECK(plan_of(program, "Fold").join == fold.join);
    }
}

TEST_CASE("Pass plans: a key naming the member is looked up, not indexed", "[pass-plans]") {
    const auto& program = linked(write_source("plan_identity", kIdentity));
    for (const auto* rule : {"Hit", "Aim"}) {
        INFO(rule);
        const auto plan = plan_of(program, rule);
        CHECK(plan.rows == PassRows::PairSnapshots);
        CHECK(plan.join == JoinMethod::Identity);
        REQUIRE(plan.equality.has_value());
        CHECK(plan.equality->identity.has_value());
        CHECK(method_text(plan) == "entity lookup");
    }
    CHECK(plan_of(program, "Hit").sink == PassSink::Body);
    CHECK(plan_of(program, "Aim").sink == PassSink::KeepRelation);
}

TEST_CASE("Pass plans: a plan does not depend on which rules are planned first", "[pass-plans]") {
    const auto& program = linked(write_source("plan_identity", kIdentity));
    const auto aim      = plan_of(program, "Aim");
    const auto hit      = plan_of(program, "Hit");
    CHECK(plan_of(program, "Hit").join == hit.join);
    CHECK(plan_of(program, "Aim").join == aim.join);
}

// Analysis rejects a keep over cells, so the rule gets one only after it was analyzed.
TEST_CASE("Pass plans: a tree walk is not fused, not narrowed and not run on a worker", "[pass-plans][tree-walks]") {
    const auto& program   = linked(fs::path(CACTUS_TEST_SOURCE_DIR) / "tests" / "fixtures" / "tree_walks_runtime.cactus");
    const auto& decorated = *program.program;
    const auto rules      = rules_by_id(program.ast.get());
    const auto lookups    = handler_lookups(decorated, [](const SymbolId&) -> const ResolvedRelation* { return nullptr; });
    const auto parallel   = plan_parallel_handlers(decorated);
    REQUIRE(decorated.execution_graph.tree_walks.size() == 5);
    for (const auto& walk : decorated.execution_graph.tree_walks) {
        for (const auto& identity : walk.handlers) {
            INFO(identity.canonical_id());
            const auto plan = plan_of(program, identity.rule.local_name);
            CHECK(plan.rows == PassRows::TreeWalk);
            CHECK(plan.join == (walk.parents_first ? JoinMethod::Identity : JoinMethod::Children));
            CHECK_FALSE(parallel.eligible.contains(identity));
            CHECK(parallel.level_of(identity) == nullptr);
            CHECK_FALSE(is_fused_projector(decorated, identity));
            const auto handler = std::ranges::find(decorated.execution_graph.handlers, identity, &HandlerNode::identity);
            const auto level   = classify_phase_handler(*handler, rules.at(identity.rule), lookups);
            CHECK((!level.has_value() || level->level == HandlerLevel::EveryActivation));
        }
    }
}

TEST_CASE("Pass plans: a combination the backend cannot print names the rule", "[pass-plans]") {
    ProgramPipeline pipeline(fs::path(CACTUS_TEST_BINARY_DIR) / "pass_plans" / "build" / "plan_cells_keep");
    auto program = pipeline.link(write_source("plan_cells_keep", R"(module plan_cells_keep

use std.core

enum Item:
    Key
    Gem

trait Stock:
    dim item: Item
    var count: int = 0

entity Bag:
    Stock

rule Count:
    each: slot in Stock
    on tick:
        slot.count += 1
)"));
    INFO(program.describe());
    REQUIRE_FALSE(program.has_errors());
    for (auto& declaration : program.ast->declarations) {
        if (auto* rule = std::get_if<RuleNode>(&declaration); rule != nullptr && rule->name == "Count") {
            rule->keep.emplace();
        }
    }
    REQUIRE_THROWS_AS(plan_of(program, "Count"), CodegenError);
    try {
        (void)plan_of(program, "Count");
    } catch (const CodegenError& error) {
        CHECK(std::string(error.what()).contains("'Count'"));
    }
}

namespace {

std::vector<PassAdvice> advice_of(const std::string& file, const std::string& rule) {
    const auto& program = linked(fs::path(CACTUS_TEST_SOURCE_DIR) / file);
    const auto rules    = rules_by_id(program.ast.get());
    const auto found    = std::ranges::find_if(rules, [&](const auto& entry) { return entry.first.local_name == rule; });
    REQUIRE(found != rules.end());
    return pass_advice(*found->second, plan_of(program, rule));
}

}  // namespace

TEST_CASE("Pass plans: a hashed key part is reported once, at the key", "[pass-plans][diagnostics]") {
    const auto advice = advice_of("tests/fixtures/cost_report/handlers.cactus", "Copy");
    REQUIRE(advice.size() == 1);
    CHECK(advice[0].location.line == 55);
    CHECK(advice[0].location.column == 19);
    CHECK(advice[0].message ==
          "pair rule 'Copy' hashes its equality key on the int field 'Base.id': no range fixes it by constants or one "
          "container, and a declared `in range(...)` would allow dense addressing");

    // Every branch of an `or` keys the same field, so it is reported once.
    const auto& program = linked(write_source("plan_branches", R"(module plan_branches

use std.core

trait Cell:
    let depth: int

entity Top:
    Cell:
        depth = 0

entity Below:
    Cell:
        depth = 1

rule Touch:
    pairs:
        a: Cell
        b: Cell
    where: (b[Cell].depth == a[Cell].depth + 1) or (b[Cell].depth == a[Cell].depth - 1)
    on fixed_tick:
        let x = 1
)"));
    const auto plan = plan_of(program, "Touch");
    CHECK(plan.join == JoinMethod::HashedIndex);
    const auto rules = rules_by_id(program.ast.get());
    const auto touch = std::ranges::find_if(rules, [](const auto& entry) { return entry.first.local_name == "Touch"; });
    REQUIRE(touch != rules.end());
    const auto branches = pass_advice(*touch->second, plan);
    REQUIRE(branches.size() == 1);
    CHECK(branches[0].message.contains("'Cell.depth'"));
}

TEST_CASE("Pass plans: ranged and identity keys give no advice", "[pass-plans][diagnostics]") {
    CHECK(advice_of("tests/fixtures/perf/perf_static_keep.cactus", "NeighborLinks").empty());
    const auto& program = linked(write_source("plan_identity", kIdentity));
    const auto rules    = rules_by_id(program.ast.get());
    const auto hit      = std::ranges::find_if(rules, [](const auto& entry) { return entry.first.local_name == "Hit"; });
    REQUIRE(hit != rules.end());
    CHECK(pass_advice(*hit->second, plan_of(program, "Hit")).empty());
}

namespace {

// Every example program: each top-level file, and the main module of each example directory.
// `large` selects only the examples that take minutes to compile, or only the others.
std::vector<fs::path> example_programs(bool large) {
    std::vector<fs::path> programs;
    for (const auto& entry : fs::directory_iterator(fs::path(CACTUS_TEST_SOURCE_DIR) / "examples")) {
        if ((entry.path().filename() == "cactus-dungeon") != large) {
            continue;
        }
        if (entry.is_regular_file() && entry.path().extension() == ".cactus") {
            programs.push_back(entry.path());
        } else if (entry.is_directory() && fs::exists(entry.path() / "main.cactus")) {
            programs.push_back(entry.path() / "main.cactus");
        }
    }
    std::ranges::sort(programs);
    return programs;
}

}  // namespace

namespace {

// The reported method of every pass of `root` is the one its code is printed from.
void check_reports_agree(const fs::path& root) {
    INFO(root.string());
    const auto& program = linked(root);
    const auto planned  = CppEnttCodegen::plan(*program.program);
    PassMethods printed;
    (void)CppEnttCodegen::generate(*program.program, &printed);
    for (const auto& [handler, method] : printed) {
        INFO(handler);
        const auto found = planned.methods.find(handler);
        REQUIRE(found != planned.methods.end());
        CHECK(found->second == method);
    }
    for (const auto& node : program.program->execution_graph.handlers) {
        const bool printed_here = node.identity.trigger != drawing_rule_trigger() &&
                                  !is_fused_projector(*program.program, node.identity) &&
                                  planned.methods.contains(node.identity.canonical_id());
        CHECK((!printed_here || printed.contains(node.identity.canonical_id())));
    }
}

}  // namespace

TEST_CASE("Pass plans: the reported method of every pass is the one its code is printed from",
          "[pass-plans][examples]") {
    for (const auto& root : example_programs(false)) {
        check_reports_agree(root);
    }
}

// Hidden: the dungeon takes minutes to compile. Run with `test_pass_plans "[large-examples]"`.
TEST_CASE("Pass plans: the dungeon's reported methods are the ones its code is printed from",
          "[.][pass-plans][large-examples]") {
    for (const auto& root : example_programs(true)) {
        check_reports_agree(root);
    }
}

// A refactor of the planner must not change a benchmarked pass's method without updating its record.
TEST_CASE("Pass plans: every perf fixture keeps its recorded methods", "[pass-plans][perf-fixtures]") {
    const auto perf = fs::path(CACTUS_TEST_SOURCE_DIR) / "tests" / "fixtures" / "perf";
    std::size_t fixtures = 0;
    for (const auto& entry : fs::directory_iterator(perf)) {
        if (entry.path().extension() != ".cactus") {
            continue;
        }
        INFO(entry.path().string());
        ++fixtures;
        const auto planned = CppEnttCodegen::plan(*linked(entry.path()).program);
        std::ifstream record(perf / "methods" / (entry.path().stem().string() + ".txt"));
        REQUIRE(record.is_open());
        std::size_t lines = 0;
        for (std::string line; std::getline(record, line);) {
            const auto split = line.find("  ");
            REQUIRE(split != std::string::npos);
            const auto handler = line.substr(0, split);
            INFO(handler);
            ++lines;
            const auto found = planned.methods.find(handler);
            REQUIRE(found != planned.methods.end());
            CHECK(found->second == line.substr(split + 2));
        }
        CHECK(lines > 0);
    }
    CHECK(fixtures > 0);
}

TEST_CASE("Pass plans: the method text names the join, else the rows", "[pass-plans]") {
    CHECK(method_text(PassPlan{.rows = PassRows::PairSnapshots, .join = JoinMethod::Sap}) == "SAP");
    CHECK(method_text(PassPlan{.rows = PassRows::PairSnapshots, .join = JoinMethod::StaticStore}) ==
          "shared static store");
    CHECK(method_text(PassPlan{.rows = PassRows::PairSnapshots, .join = JoinMethod::DenseIndex}) == "dense index");
    CHECK(method_text(PassPlan{.rows = PassRows::PairSnapshots, .join = JoinMethod::HashedIndex}) == "hashed index");
    CHECK(method_text(PassPlan{.rows = PassRows::StorageWalk}) == "storage walk");
    CHECK(method_text(PassPlan{.rows = PassRows::Sorted}) == "sort");
    CHECK(method_text(PassPlan{.rows = PassRows::Cells}) == "cells");
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
