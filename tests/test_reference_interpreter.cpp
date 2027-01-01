#include "backends/interp/interpreter.hpp"
#include "backends/interp/world.hpp"
#include "common/cactus_runtime.hpp"
#include "common/persistence_metadata.hpp"
#include "linked_program.hpp"
#include "reference_diff_known.hpp"
#include "tree_walk_expected.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <filesystem>
#include <format>
#include <string>

using cactus::interp::Consumers;
using cactus::interp::Fields;
using cactus::interp::Interpreter;
using cactus::interp::Value;

namespace {

std::filesystem::path shared_fixtures() {
    return std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / "tests" / "fixtures";
}

std::filesystem::path fixture_dir() {
    return shared_fixtures() / "interp";
}

// A fixture linked like the CLI links it, and the interpreter over it; the program outlives it.
struct Loaded {
    cactus_test::LinkedProgram linked;
    std::unique_ptr<Interpreter> interpreter;
    std::string diagnostics;

    Interpreter& operator*() const {
        return *interpreter;
    }
    Interpreter* operator->() const {
        return interpreter.get();
    }
};

Loaded load_file(const std::filesystem::path& path) {
    const auto build = std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "interp" / path.stem();
    cactus_test::ProgramPipeline pipeline(build);
    Loaded loaded{.linked = pipeline.build(path, {path.parent_path()}), .interpreter = nullptr, .diagnostics = {}};
    loaded.diagnostics = loaded.linked.describe();
    if (loaded.linked.has_errors() || !loaded.linked.program.has_value()) {
        return loaded;
    }
    cactus::ErrorReporter errors;
    loaded.interpreter = Interpreter::load(*loaded.linked.program, errors);
    for (const auto& diagnostic : errors.diagnostics()) {
        loaded.diagnostics += diagnostic.location.filename + ":" + std::to_string(diagnostic.location.line) + ": " +
                              diagnostic.message + "\n";
    }
    return loaded;
}

Loaded load(const std::string& name) {
    auto loaded = load_file(fixture_dir() / (name + ".cactus"));
    INFO(loaded.diagnostics);
    REQUIRE(loaded.interpreter != nullptr);
    return loaded;
}

Loaded load_existing(const std::string& relative) {
    auto loaded = load_file(shared_fixtures() / relative);
    INFO(loaded.diagnostics);
    REQUIRE(loaded.interpreter != nullptr);
    return loaded;
}

float as_float(const Value& value) {
    return value.as<float>();
}

int as_int(const Value& value) {
    return value.as<int>();
}

// The dump's lines that start with `prefix`, in order.
std::vector<std::string> lines_with(const std::string& text, std::string_view prefix) {
    std::vector<std::string> lines;
    for (std::size_t at = 0; at < text.size();) {
        const auto end = text.find('\n', at);
        const auto line = text.substr(at, end - at);
        if (line.starts_with(prefix)) {
            lines.push_back(line);
        }
        at = end == std::string::npos ? text.size() : end + 1;
    }
    return lines;
}

// A relation's rows as `(from, to) w` from the dump, in position order.
std::vector<std::string> link_rows(const Interpreter& run, std::string_view relation) {
    std::vector<std::string> rows;
    for (const auto& line : lines_with(run.dump(), std::string(relation) + "(")) {
        if (line.contains(").")) {
            rows.back() += " " + line.substr(line.find(" = ") + 3);
        } else {
            rows.push_back(line.substr(relation.size()));
        }
    }
    return rows;
}

}  // namespace

TEST_CASE("World dump: identities, markers and exact floats", "[interp][dump]") {
    cactus::interp::World world({{.canonical = "m.Mark", .fields = {}},
                                 {.canonical = "m.Pos", .fields = {"x", "home"}}});
    const auto first  = world.issue();
    const auto second = world.issue();
    world.make_live(first);
    world.make_live(second);
    world.put(first, 1, {Value{0.1F}, Value{cactus::interp::EntityValue{.issue = second}}});
    world.put(second, 0, {});
    world.put(second, 1, {Value{-2.0F}, Value{cactus::interp::EntityValue{.issue = 0}}});
    CHECK(world.dump() ==
          "#1\n"
          "#1 m.Pos.x = 0x1.99999ap-4\n"
          "#1 m.Pos.home = #2\n"
          "#2\n"
          "#2 m.Mark\n"
          "#2 m.Pos.x = -0x1p+1\n"
          "#2 m.Pos.home = none\n");
    world.destroy(second);
    CHECK(world.dump() ==
          "#1\n"
          "#1 m.Pos.x = 0x1.99999ap-4\n"
          "#1 m.Pos.home = #2 stale\n");
}

TEST_CASE("World dump: identities are numbered by creation rank, not by issue", "[interp][dump]") {
    cactus::interp::World world({{.canonical = "m.Pos", .fields = {"x", "home"}}});
    const auto early  = world.issue();
    const auto never  = world.issue();
    const auto late   = world.issue();
    const auto passed = world.issue();
    world.make_live(late);
    world.make_live(passed);
    world.make_live(early);
    world.destroy(passed);
    world.put(late, 0, {Value{1.0F}, Value{cactus::interp::EntityValue{.issue = passed}}});
    world.put(early, 0, {Value{2.0F}, Value{cactus::interp::EntityValue{.issue = never}}});
    CHECK(world.dump() ==
          "#1\n"
          "#1 m.Pos.x = 0x1p+0\n"
          "#1 m.Pos.home = #2 stale\n"
          "#3\n"
          "#3 m.Pos.x = 0x1p+1\n"
          "#3 m.Pos.home = none\n");
    CHECK(world.rank(early) == 3);
    CHECK(world.rank(never) == 0);
}

TEST_CASE("§8.1: a reader sees the new value but the old membership", "[interp][trace]") {
    auto run = load("writer_before_reader");
    run->start();
    run->activate("tick");
    CHECK(as_float(run->field("Car", "Speed", "v")) == 2.0F);
    CHECK(as_float(run->field("Car", "Pos", "x")) == 2.0F);
    CHECK(run->has(run->entity("Car"), "Fast"));
    run->activate("tick");
    CHECK(as_float(run->field("Car", "Speed", "v")) == 4.0F);
    CHECK(as_float(run->field("Car", "Pos", "x")) == 2.0F);
}

TEST_CASE("§8.4: an event cycle waits for its clock, an acyclic chain does not", "[interp][trace]") {
    auto run = load_existing("delivery_clocks_runtime.cactus");
    run->start();
    for (int repetition = 0; repetition < 3; ++repetition) {
        run->activate("fixed_tick");
    }
    CHECK(as_int(run->field("Front", "Door", "knocks")) == 3);
    CHECK(as_int(run->field("Front", "Seen", "count")) == 4);
    CHECK(run->delayed("fixed_tick") == 1);
    run->activate("tick");
    CHECK(as_int(run->field("Stats", "Counter", "chain_end")) == 1);
    CHECK(as_int(run->field("Front", "Echoes", "hops")) == 1);
    run->drain_host();
    CHECK(as_int(run->field("Front", "Echoes", "hops")) == 2);
}

TEST_CASE("§8.2: commuting Accum writes are rounded once", "[interp][trace]") {
    auto run = load("commuting_accumulation");
    run->start();
    run->activate("tick");
    CHECK(as_float(run->field("Patient", "Health", "hp")) == 9.25F);
    CHECK(as_float(run->field("Patient", "Tint", "r")) == 1.0F);
}

TEST_CASE("§8.3: a spawn is invisible until its commit round", "[interp][trace]") {
    auto run = load("spawn_until_commit");
    run->start();
    run->activate("tick");
    CHECK(as_int(run->field("Bank", "Counter", "seen")) == 0);
    CHECK(run->carriers("Coin").size() == 1);
    run->activate("tick");
    CHECK(as_int(run->field("Bank", "Counter", "seen")) == 1);
    CHECK(run->carriers("Coin").size() == 2);
}

TEST_CASE("§8.5: lifecycle changes are delivered one commit round later", "[interp][trace]") {
    auto run = load("lifecycle_rounds");
    run->start();
    run->activate("tick");
    const auto ghost = run->entity("Ghost");
    CHECK(run->has(ghost, "Dying"));
    CHECK(run->has(ghost, "Fading"));
    CHECK(as_int(run->field("Ghost", "Fade", "steps")) == 1);
}

TEST_CASE("§8.5: a lifecycle cycle commits one change per activation", "[interp][trace]") {
    auto run = load("lifecycle_pulse");
    run->start();
    run->activate("tick");
    const auto heart = run->entity("Heart");
    CHECK(run->dump().ends_with("delayed std.core.tick: removed lifecycle_pulse.Pulse -> #2 for "
                                "lifecycle_pulse.OnRemoved/on removed lifecycle_pulse.Pulse\n"));
    CHECK(run->dump(Consumers::Hidden).ends_with("delayed std.core.tick: removed lifecycle_pulse.Pulse -> #2\n"));
    CHECK(as_int(run->field("Heart", "Beat", "adds")) == 1);
    CHECK(as_int(run->field("Heart", "Beat", "removes")) == 0);
    CHECK_FALSE(run->has(heart, "Pulse"));
    CHECK(run->delayed("tick") == 1);
    run->activate("tick");
    CHECK(as_int(run->field("Heart", "Beat", "removes")) == 1);
    CHECK(run->has(heart, "Pulse"));
    CHECK(run->delayed("tick") == 1);
    run->activate("tick");
    CHECK(as_int(run->field("Heart", "Beat", "adds")) == 2);
    CHECK_FALSE(run->has(heart, "Pulse"));
}

TEST_CASE("§8.7: an occurrence for a destroyed recipient is dropped", "[interp][trace]") {
    auto run = load("stale_recipient");
    run->start();
    run->activate("tick");
    CHECK(as_int(run->field("Holder", "Count", "n")) == 0);
    CHECK(run->carriers("Victim").empty());
}

TEST_CASE("§8.7: a read between deltas rounds each interval once", "[interp][trace]") {
    auto run = load_existing("accumulation_per_cell/accumulation_per_cell.cactus");
    run->start();
    run->activate("tick");
    CHECK(as_float(run->field("First", "Seen", "level")) == 1.0e8F);
    CHECK(as_float(run->field("First", "Pool", "level")) == 0.0F);
    CHECK(as_float(run->field("Second", "Pool", "level")) == 1.0F);
    CHECK(as_float(run->field("Meter", "Probe", "level")) == -1.0F);
    CHECK(as_float(run->field("Meter", "Gauge", "level")) == 1.0F);
}

TEST_CASE("An existing fixture runs by path: a lifecycle trigger no cycle delays", "[interp][fixture]") {
    auto run = load_existing("lifecycle_without_delay_runtime.cactus");
    run->start();
    run->activate("tick");
    CHECK(as_int(run->field("Front", "Door", "knocks")) == 1);
    CHECK(as_int(run->field("Board", "Tally", "marks")) == 1);
    CHECK_FALSE(run->has(run->entity("Front"), "Mark"));
}

TEST_CASE("Programs outside the fragment are rejected with their locations", "[interp][fragment]") {
    const auto run = load_file(fixture_dir() / "outside_fragment.cactus");
    INFO(run.diagnostics);
    CHECK(run.interpreter == nullptr);
    for (const auto* expected :
         {"outside_fragment.cactus:62: `first_hit` is not supported",
          "outside_fragment.cactus:68: `text.format` of an entity or asset handle is not supported",
          "outside_fragment.cactus:101: an `extern rule` is not supported",
          "outside_fragment.cactus:115: `extern func std.input.wheel_delta` is not supported"}) {
        CHECK(run.diagnostics.contains(expected));
    }
}

TEST_CASE("Startup arrival fires added before load", "[interp][startup]") {
    auto run = load("arrival_before_load");
    run->start();
    CHECK(as_int(run->field("Log", "Order", "digits")) == 12);
}

TEST_CASE("The dump names identities by creation order", "[interp][dump]") {
    auto run = load("spawn_until_commit");
    run->start();
    run->activate("tick");
    CHECK(run->dump() ==
          "#1\n"
          "#1 std.core.KeepOnLoad\n"
          "#1 std.core.Pace.scale = 0x1p+0\n"
          "#2\n"
          "#2 spawn_until_commit.Counter.seen = 0\n"
          "#3\n"
          "#3 spawn_until_commit.Coin\n");
}

TEST_CASE("Math and random natives match the runtime bit for bit", "[interp][natives]") {
    namespace math   = cactus::runtime::stdlib::math;
    namespace random = cactus::runtime::stdlib::random;
    auto run         = load("natives_and_host");
    run->start();
    run->activate("tick", Fields{{"dt", Value{0.25F}}});
    const auto bits = [](float value) { return std::bit_cast<std::uint32_t>(value); };
    CHECK(bits(as_float(run->field("Lab", "Results", "root"))) == bits(math::sqrt(2.0F)));
    CHECK(bits(as_float(run->field("Lab", "Results", "angle"))) == bits(math::atan2(1.0F, 3.0F)));
    CHECK(bits(as_float(run->field("Lab", "Results", "span"))) == bits(math::vec2::length(Vector2{3.0F, 4.5F})));
    const auto cross = math::vec3::cross(Vector3{1.0F, 2.0F, 3.0F}, Vector3{-2.0F, 0.5F, 4.0F});
    CHECK(run->field("Lab", "Results", "cross").as<Vector3>().z == cross.z);
    const auto turned = math::quat::rotate(math::quat::from_euler(0.3F, 0.7F, -0.2F), Vector3{1.0F, 0.0F, 0.0F});
    const auto got    = run->field("Lab", "Results", "turned").as<Vector3>();
    CHECK(bits(got.x) == bits(turned.x));
    CHECK(bits(got.y) == bits(turned.y));
    CHECK(bits(got.z) == bits(turned.z));
    CHECK(bits(as_float(run->field("Lab", "Results", "draw"))) ==
          bits(random::sample(random::advance(random::seeded(7)), random::uniform(0.0F, 1.0F))));
    CHECK(as_int(run->field("Lab", "Results", "roll")) ==
          random::sample_int(random::seeded(7), random::uniform_int(1, 6)));
    CHECK(bits(as_float(run->field("Lab", "Results", "mixed"))) == bits(math::lerp(0.1F, 0.7F, 0.3F)));
    auto generator = random::seeded(7);
    for (const auto* drawn : {"first", "second", "third"}) {
        CHECK(bits(as_float(run->field("Lab", "Results", drawn))) ==
              bits(random::sample(generator, random::uniform(0.0F, 1.0F))));
        generator = random::advance(generator);
    }
}

TEST_CASE("Phase fields, bounded loops and user funcs", "[interp][host]") {
    auto run = load("natives_and_host");
    run->start();
    run->activate("tick", Fields{{"dt", Value{0.25F}}});
    run->activate("tick", Fields{{"dt", Value{0.5F}}});
    CHECK(as_float(run->field("Lab", "Results", "steps")) == 0.75F);
    CHECK(as_int(run->field("Lab", "Results", "loop_sum")) == 6);
    CHECK(as_int(run->field("Lab", "Results", "halves")) == 3);
}

TEST_CASE("Input is host state read between activations", "[interp][input]") {
    auto run = load("natives_and_host");
    run->start();
    run->set_button("Jump", true, true, false);
    run->activate("tick");
    run->set_button("Jump", false, true, false);
    run->activate("tick");
    run->set_button("Jump", false, false, true);
    run->activate("tick");
    CHECK(as_int(run->field("Lab", "Inputs", "jumps")) == 1);
    CHECK(as_int(run->field("Lab", "Inputs", "held")) == 2);
    CHECK(as_int(run->field("Lab", "Inputs", "released")) == 1);
}

TEST_CASE("Host events wait for a drain; nothing changes without a request", "[interp][host]") {
    auto run = load("natives_and_host");
    run->start();
    const auto before = run->dump();
    CHECK(run->dump() == before);
    run->post("Hit", Fields{{"amount", Value{3}}});
    CHECK(as_int(run->field("Lab", "Hits", "total")) == 0);
    run->drain_host();
    CHECK(as_int(run->field("Lab", "Hits", "total")) == 3);
    run->post("Hit", Fields{{"amount", Value{2}}}, run->entity("Lab"));
    run->drain_host();
    CHECK(as_int(run->field("Lab", "Hits", "total")) == 5);
}

TEST_CASE("Two runs of one program dump the same text", "[interp][dump]") {
    const auto once = [] {
        auto run = load("natives_and_host");
        run->start();
        run->activate("tick", Fields{{"dt", Value{0.25F}}});
        return run->dump();
    };
    CHECK(once() == once());
}

TEST_CASE("unload runs its handlers and drops the delayed queues", "[interp][host]") {
    auto run = load("lifecycle_pulse");
    run->start();
    run->activate("tick");
    CHECK(run->delayed("tick") == 1);
    run->stop();
    CHECK(run->delayed("tick") == 0);
    CHECK(run->carriers("Beat").empty());
}

TEST_CASE("§10 F7: closing the gate mid-pass does not stop the pass", "[interp][when]") {
    auto run = load("when_per_row");
    run->start();
    run->activate("tick");
    CHECK(as_int(run->field("A", "Unit", "hits")) == 1);
    CHECK(as_int(run->field("B", "Unit", "hits")) == 1);
    run->activate("tick");
    CHECK(as_int(run->field("A", "Unit", "hits")) == 1);
}

namespace {

// Posts a host event and runs it as its own activation.
void send(Loaded& run, std::string_view event, std::uint64_t recipient = 0) {
    run->post(event, {}, recipient);
    run->drain_host();
}

std::uint64_t handle(const Value& value) {
    return value.as<cactus::interp::EntityValue>().issue;
}

}  // namespace

TEST_CASE("Order by sorts with stable ties", "[interp][pipeline]") {
    auto run = load("pass_pipeline");
    run->start();
    send(run, "Sort");
    CHECK(as_int(run->field("Book", "Log", "sorted")) == 213);
}

TEST_CASE("A global limit keeps the first rows in domain or sort order", "[interp][pipeline]") {
    auto run = load("pass_pipeline");
    run->start();
    send(run, "Cap");
    send(run, "CapSorted");
    CHECK(as_int(run->field("Book", "Log", "capped")) == 12);
    CHECK(as_int(run->field("Book", "Log", "capped_sorted")) == 13);
}

TEST_CASE("An unlimited where reads live values", "[interp][pipeline]") {
    auto run = load("pass_pipeline");
    run->start();
    send(run, "Live");
    CHECK(as_int(run->field("Book", "Log", "live")) == 1);
    CHECK(as_int(run->field("Book", "Budget", "left")) == 0);
}

TEST_CASE("Global reductions fold every row before the handler", "[interp][reduce]") {
    auto run = load("pass_pipeline");
    run->start();
    send(run, "Fold");
    CHECK(as_int(run->field("Out", "Folded", "rows")) == 3);
    CHECK(as_int(run->field("Out", "Folded", "sum_n")) == 7);
    CHECK(as_float(run->field("Out", "Folded", "sum_f")) == 1.0F);
    float product = 1.0F;
    for (const float factor : {0.1F, 3.0F, 7.0F}) {
        product *= factor;
    }
    CHECK(std::bit_cast<std::uint32_t>(as_float(run->field("Out", "Folded", "prod"))) ==
          std::bit_cast<std::uint32_t>(product));
    CHECK(as_int(run->field("Out", "Folded", "lo")) == -1);
    CHECK(as_int(run->field("Out", "Folded", "hi")) == 5);
    CHECK(run->field("Out", "Folded", "any_on").as<bool>());
}

TEST_CASE("An empty reduction gets identities and defaults", "[interp][reduce]") {
    auto run = load("pass_pipeline");
    run->start();
    send(run, "FoldNone");
    CHECK(as_int(run->field("Out", "Empty", "rows")) == 0);
    CHECK(as_int(run->field("Out", "Empty", "sum_n")) == 0);
    CHECK(as_int(run->field("Out", "Empty", "lo")) == -7);
    CHECK_FALSE(run->field("Out", "Empty", "any_on").as<bool>());
}

TEST_CASE("A NaN input makes min and max NaN", "[interp][reduce]") {
    auto run = load("pass_pipeline");
    run->start();
    send(run, "Spoil");
    send(run, "FoldWild");
    CHECK(std::isnan(as_float(run->field("Out", "WildOut", "lo"))));
    CHECK(std::isnan(as_float(run->field("Out", "WildOut", "hi"))));
}

TEST_CASE("A pair pass runs the directed product; without excludes members", "[interp][pairs]") {
    auto run = load("pair_passes");
    run->start();
    send(run, "Product");
    CHECK(as_int(run->field("Book", "Log", "product")) == 11122122);
    CHECK(as_int(run->field("Book", "Log", "unshielded")) == 1121);
}

TEST_CASE("Pair bindings and their aliases read live values", "[interp][pairs]") {
    auto run = load("pair_passes");
    run->start();
    send(run, "Read");
    CHECK(as_int(run->field("Book", "Log", "read")) == 30);
}

TEST_CASE("Pair limits: global, and one per binding after order by", "[interp][pairs]") {
    auto run = load("pair_passes");
    run->start();
    send(run, "Capped");
    CHECK(as_int(run->field("Book", "Log", "capped")) == 1112);
    CHECK(as_int(run->field("Book", "Log", "per_a")) == 1222);
}

TEST_CASE("A two-sided limit picks a greedy matching and writes the provably-one binding", "[interp][pairs]") {
    auto run = load("pair_passes");
    run->start();
    send(run, "Match");
    CHECK(as_int(run->field("W1", "Worker", "job")) == 1);
    CHECK(as_int(run->field("W2", "Worker", "job")) == 2);
}

TEST_CASE("A handler's write does not change an aggregate of its pass", "[interp][pairs][reduce]") {
    auto run = load("pair_passes");
    run->start();
    send(run, "Gather");
    CHECK(as_int(run->field("Red", "Team", "total")) == 3);
    CHECK(as_int(run->field("Blue", "Team", "total")) == 3);
}

TEST_CASE("A reduced pass filters every row before its first handler", "[interp][pairs][reduce]") {
    auto run = load("pair_passes");
    run->start();
    send(run, "Recheck");
    CHECK(as_int(run->field("Alpha", "Squad", "seen")) == 1);
    CHECK(as_int(run->field("Beta", "Squad", "seen")) == 1);
    CHECK(as_int(run->field("Alpha", "Squad", "total")) == 11);
}

TEST_CASE("Reduce per binding: group and row filters, empty groups, best ties and NaN keys",
          "[interp][pairs][reduce]") {
    auto run = load("pair_passes");
    run->start();
    send(run, "Spoil");
    send(run, "Staff");
    CHECK(as_int(run->field("C1", "Crew", "size")) == 3);
    CHECK(run->field("C1", "Crew", "busy").as<bool>());
    CHECK(as_int(run->field("C1", "Crew", "lo")) == 1);
    CHECK(handle(run->field("C1", "Crew", "top")) == run->entity("M1"));
    CHECK(as_int(run->field("C2", "Crew", "size")) == 0);
    CHECK_FALSE(run->field("C2", "Crew", "busy").as<bool>());
    CHECK(as_int(run->field("C2", "Crew", "lo")) == -7);
    CHECK(as_int(run->field("C3", "Crew", "size")) == -1);
    CHECK(run->field("C3", "Crew", "busy").as<bool>());
}

TEST_CASE("A targeted occurrence runs the tuples that name its recipient", "[interp][pairs]") {
    auto run = load("pair_passes");
    run->start();
    send(run, "Poke", run->entity("B"));
    CHECK(as_int(run->field("Book", "Log", "poked")) == 122122);
}

TEST_CASE("Each repetition sees the previous one's writes", "[interp][repeat]") {
    auto run = load("repeat_passes");
    run->start();
    run->activate("tick");
    CHECK(as_int(run->field("P1", "Step", "x")) == 2);
    CHECK(as_int(run->field("P2", "Step", "x")) == 2);
    CHECK(as_int(run->field("L1", "Link", "x")) == 2);
}

TEST_CASE("Templates with parameters build entities", "[interp][templates]") {
    auto run = load("template_params");
    run->start();
    CHECK(as_float(run->field("First", "Mover", "speed")) == 1.0F);
    CHECK(as_int(run->field("First", "Mover", "label")) == 7);
    CHECK(as_float(run->field("Second", "Mover", "speed")) == 2.5F);
    send(run, "Make");
    const auto movers = run->carriers("Mover");
    REQUIRE(movers.size() == 3);
    CHECK(as_float(run->field(movers.back(), "Mover", "speed")) == 3.0F);
    CHECK(as_int(run->field(movers.back(), "Mover", "label")) == 7);
}

TEST_CASE("Range loops count toward end and stop before the int limit", "[interp][loops]") {
    auto run = load("loops_and_format");
    run->start();
    for (const auto* event : {"Sum", "Stride", "Still"}) {
        send(run, event);
    }
    CHECK(as_int(run->field("Book", "Out", "total")) == 10);
    CHECK(as_int(run->field("Book", "Out", "count")) == 2);
    CHECK(as_int(run->field("Book", "Out", "still")) == 0);
    CHECK(as_int(run->field("Book", "Out", "back")) == 0);
}

TEST_CASE("text.format matches std::format over the same C++ values", "[interp][format]") {
    auto run = load("loops_and_format");
    run->start();
    send(run, "Format");
    CHECK(run->field("Book", "Out", "line").as<std::string>() ==
          std::format("{} {} {} {} {:>7.2f}|{{}}", 3, 0.1F, true, std::string{"x"}, 2.5F));
    CHECK(run->field("Book", "Out", "swapped").as<std::string>() == std::format("{1}/{0}", -7, 0.0000001F));
}

namespace {

// The live carrier of `Tag` whose `n` is `n`; 0 when none.
std::uint64_t tagged(const Loaded& run, int n) {
    for (const auto entity : run->carriers("Tag")) {
        if (as_int(run->field(entity, "Tag", "n")) == n) {
            return entity;
        }
    }
    return 0;
}

std::vector<int> tag_order(const Loaded& run) {
    std::vector<int> order;
    for (const auto entity : run->carriers("Tag")) {
        order.push_back(as_int(run->field(entity, "Tag", "n")));
    }
    return order;
}

std::uint64_t parent_of(const Loaded& run, std::uint64_t entity) {
    return handle(run->field(entity, "Parent", "parent"));
}

bool carries(const Loaded& run, std::string_view trait, std::uint64_t entity) {
    return std::ranges::contains(run->carriers(trait), entity);
}

}  // namespace

TEST_CASE("Explicit hierarchy order determines child survival", "[interp][hierarchy-order]") {
    for (const std::string_view event : {"SaveChild", "SaveOwn", "DropChild", "DropOwn"}) {
        CAPTURE(event);
        auto run = load_file(std::filesystem::path(CACTUS_TEST_SOURCE_DIR) /
                             "examples/stdlib-fixtures/hierarchy_order.cactus");
        INFO(run.diagnostics);
        REQUIRE(run.interpreter != nullptr);
        run->start();
        const auto child = run->entity("C");
        REQUIRE(carries(run, "Parent", child));
        send(run, event);
        CHECK(run->carriers("Root").empty());
        CHECK(carries(run, "Child", child) == event.starts_with("Save"));
        CHECK_FALSE(carries(run, "Parent", child));
    }
}

TEST_CASE("Explicit order decides what commands that check each other do", "[interp][commit-order]") {
    const auto after = [](std::string_view sample, std::string_view event) {
        CAPTURE(event);
        auto run = load_file(std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / "examples/stdlib-fixtures" / sample);
        INFO(run.diagnostics);
        REQUIRE(run.interpreter != nullptr);
        run->start();
        send(run, event);
        return run;
    };
    const auto logged = [&](std::string_view event, std::string_view field) {
        auto run = after("commit_order.cactus", event);
        run->activate("tick");
        return as_int(run->field("Book", "Log", field));
    };
    CHECK(logged("RowsForward", "first_row") == 1);
    CHECK(logged("RowsBackward", "first_row") == 2);
    CHECK(logged("OneFirst", "oldest") == 1);
    CHECK(logged("TwoFirst", "oldest") == 2);
    CHECK(link_rows(*after("commit_order.cactus", "NodeFirst").interpreter, "commit_order.Near").size() == 1);
    CHECK(link_rows(*after("commit_order.cactus", "RowFirst").interpreter, "commit_order.Near").empty());
    CHECK(after("commit_order.cactus", "PlaceFirst")->carriers("Spot").size() == 1);
    CHECK(after("commit_order.cactus", "LossFirst")->carriers("Spot").empty());
    CHECK(as_int(after("merged_delivery.cactus", "MarkFirst")->field("Target", "Log", "last")) == 2);
    CHECK(as_int(after("merged_delivery.cactus", "BlueFirst")->field("Target", "Log", "last")) == 1);
}

TEST_CASE("Explicit order decides what commands on parent links do", "[interp][hierarchy-order]") {
    const auto after = [](std::string_view event) {
        CAPTURE(event);
        auto run = load_file(std::filesystem::path(CACTUS_TEST_SOURCE_DIR) /
                             "examples/stdlib-fixtures/hierarchy_links.cactus");
        INFO(run.diagnostics);
        REQUIRE(run.interpreter != nullptr);
        run->start();
        send(run, event);
        return run;
    };
    for (const std::string_view event : {"AttachFirst", "AttachLast", "SpawnFirst", "SpawnLast"}) {
        const auto run = after(event);
        CAPTURE(event);
        CHECK(run->carriers("Root").empty());
        const auto* child = event.starts_with("Attach") ? "Child" : "Kid";
        CHECK(run->carriers(child).size() == (event.ends_with("Last") ? 1U : 0U));
    }
    for (const std::string_view event : {"LeftFirst", "RightFirst"}) {
        const auto run = after(event);
        CAPTURE(event);
        CHECK(carries(run, "Parent", run->entity("A")) == (event == "LeftFirst"));
        CHECK(carries(run, "Parent", run->entity("B")) == (event == "RightFirst"));
    }
}

TEST_CASE("Template uses build the composed archetype", "[interp][templates]") {
    auto run = load("hierarchy_trees");
    run->start();
    const auto squire = run->entity("Squire");
    CHECK(as_int(run->field(squire, "Size", "value")) == 9);
    CHECK(as_int(run->field(squire, "Tag", "n")) == 1);
    CHECK(as_int(run->field(squire, "Banner", "n")) == 2);
    CHECK(carries(run, "Knighted", squire));
    const auto leaf = tagged(run, 12);
    REQUIRE(leaf != 0);
    const auto left = parent_of(run, leaf);
    CHECK(as_int(run->field(left, "Size", "value")) == 5);
    CHECK(as_int(run->field(left, "Tag", "n")) == 1);
}

TEST_CASE("Declared trees load parent-first with their Parent links", "[interp][hierarchy]") {
    auto run = load("hierarchy_trees");
    run->start();
    const auto order = tag_order(run);
    const auto at    = [&order](int n) { return std::ranges::find(order, n) - order.begin(); };
    CHECK(at(30) < at(31));
    const auto grove_at = at(10);
    REQUIRE(grove_at + 4 <= std::ssize(order));
    CHECK(std::vector(order.begin() + grove_at, order.begin() + grove_at + 4) == std::vector{10, 1, 12, 1});
    CHECK(at(60) + 1 == at(61));
    CHECK(at(61) + 1 == at(62));
    CHECK(parent_of(run, run->entity("Late")) == run->entity("Early"));
    const auto grove = run->entity("Grove");
    const auto leaf  = tagged(run, 12);
    REQUIRE(leaf != 0);
    CHECK(parent_of(run, parent_of(run, leaf)) == grove);
    CHECK(parent_of(run, run->entity("C")) == run->entity("R"));
}

TEST_CASE("A spawned tree gets ordinals in preorder and its child overrides", "[interp][hierarchy]") {
    auto run = load("hierarchy_trees");
    run->start();
    const auto before = run->carriers("Tag").size();
    send(run, "Grow");
    const auto all = run->carriers("Tag");
    REQUIRE(all.size() == before + 4);
    const std::vector spawned(all.end() - 4, all.end());
    std::vector<int> tags;
    for (const auto entity : spawned) {
        tags.push_back(as_int(run->field(entity, "Tag", "n")));
    }
    CHECK(tags == std::vector{10, 1, 12, 1});
    CHECK(parent_of(run, spawned[1]) == spawned[0]);
    CHECK(parent_of(run, spawned[2]) == spawned[1]);
    CHECK(parent_of(run, spawned[3]) == spawned[0]);
    CHECK(as_int(run->field(spawned[1], "Size", "value")) == 5);
    CHECK(as_int(run->field(spawned[3], "Size", "value")) == 9);
    CHECK(carries(run, "Knighted", spawned[3]));
}

TEST_CASE("A spawned tree's lifecycle changes follow preorder, then trait order", "[interp][hierarchy]") {
    auto run = load("hierarchy_trees");
    run->start();
    const auto before = run->field("Book", "Log", "arrivals").as<std::string>();
    send(run, "Grow");
    const auto after = run->field("Book", "Log", "arrivals").as<std::string>();
    CHECK(after.substr(before.size()) == "T10;S5;T1;T12;S9;T1;");
}

TEST_CASE("§8.10: a reparent that would close a cycle does nothing, then a cascade", "[interp][trace][hierarchy]") {
    auto run = load("hierarchy_trees");
    run->start();
    const auto c = run->entity("C");
    const auto x = run->entity("X");
    const auto counted = as_int(run->field("Book", "Log", "parented"));
    send(run, "Shuffle");
    CHECK_FALSE(carries(run, "Tag", run->entity("R")));
    CHECK(carries(run, "Tag", c));
    CHECK(parent_of(run, c) == x);
    CHECK_FALSE(carries(run, "Parent", x));
    CHECK(as_int(run->field("Book", "Log", "parented")) == counted);
}

TEST_CASE("Of two crossing reparents the second does nothing", "[interp][hierarchy]") {
    auto run = load("hierarchy_trees");
    run->start();
    const auto counted = as_int(run->field("Book", "Log", "parented"));
    send(run, "Cross");
    CHECK(parent_of(run, run->entity("A")) == run->entity("B"));
    CHECK_FALSE(carries(run, "Parent", run->entity("B")));
    CHECK(as_int(run->field("Book", "Log", "parented")) == counted + 1);
}

TEST_CASE("A reparent under an own descendant fires nothing", "[interp][hierarchy]") {
    auto run = load("hierarchy_trees");
    run->start();
    const auto counted = as_int(run->field("Book", "Log", "parented"));
    send(run, "Loop");
    CHECK_FALSE(carries(run, "Parent", run->entity("Early")));
    CHECK(parent_of(run, run->entity("Late")) == run->entity("Early"));
    CHECK(as_int(run->field("Book", "Log", "parented")) == counted);
}

TEST_CASE("Destroying a root takes its whole subtree and fires nothing", "[interp][hierarchy]") {
    auto run = load("hierarchy_trees");
    run->start();
    send(run, "Fell");
    for (const int n : {60, 61, 62}) {
        CHECK(tagged(run, n) == 0);
    }
    CHECK(tagged(run, 50) != 0);
    CHECK(as_int(run->field("Book", "Log", "departures")) == 0);
    send(run, "Strip");
    CHECK(as_int(run->field("Book", "Log", "departures")) == 1);
}

TEST_CASE("A program without std.core is outside the fragment", "[interp][fragment]") {
    const auto run = load_file(fixture_dir() / "without_core.cactus");
    CHECK(run.interpreter == nullptr);
    CHECK(run.diagnostics.contains("without_core.cactus:1: a program without the std.core phases is not supported"));
}

TEST_CASE("A std.persistence event is outside the fragment", "[interp][fragment]") {
    const auto run = load_file(fixture_dir() / "persistence_request.cactus");
    INFO(run.diagnostics);
    CHECK(run.interpreter == nullptr);
    CHECK(run.diagnostics.contains("persistence_request.cactus:18: a std.persistence event is not supported"));
    CHECK(run.diagnostics.contains("persistence_request.cactus:25: a std.persistence event is not supported"));
}

TEST_CASE("Built-in input-state calls answer from the host button state", "[interp][input]") {
    auto run = load("built_in_input");
    run->start();
    run->set_button("Jump", true, true, false);
    run->activate("input");
    run->set_button("Jump", false, true, false);
    run->activate("input");
    run->set_button("Jump", false, false, true);
    run->activate("input");
    CHECK(as_int(run->field("Pad", "Presses", "pressed")) == 1);
    CHECK(as_int(run->field("Pad", "Presses", "down")) == 2);
    CHECK(as_int(run->field("Pad", "Presses", "released")) == 1);
}

namespace {

Fields frame_of(float dt) {
    return Fields{{"dt", Value{dt}}, {"delta", Value{cactus::duration_from_seconds(cactus::runtime::clean_frame_dt(dt))}}};
}

}  // namespace

TEST_CASE("A root frame runs the phases in dependency order", "[interp][frame]") {
    auto run = load("frame_cadence");
    run->start();
    run->frame(frame_of(1.0F / 60.0F));
    CHECK(as_int(run->field("Book", "Log", "order")) == 12345);
    CHECK(as_float(run->field("Book", "Log", "last_dt")) == 1.0F / 60.0F);
    double accumulator    = static_cast<double>(1.0F / 60.0F);
    constexpr double step = 1.0 / 60.0;
    const auto due        = std::floor(accumulator / step);
    accumulator           = std::max(accumulator - (due * step), 0.0);
    CHECK(as_float(run->field("Book", "Log", "alpha")) == static_cast<float>(accumulator / step));
}

TEST_CASE("A slow frame catches up to max", "[interp][frame]") {
    auto run = load("frame_cadence");
    run->start();
    run->frame(frame_of(0.5F));
    CHECK(as_int(run->field("Book", "Log", "fixed")) == 8);
    CHECK(as_int(run->field("Book", "Log", "ticks")) == 1);
}

TEST_CASE("A root frame ends with one host drain", "[interp][frame]") {
    auto run = load_existing("delivery_clocks_runtime.cactus");
    run->start();
    CHECK(as_int(run->field("Front", "Echoes", "hops")) == 1);
    run->frame(frame_of(3.5F / 60.0F));
    CHECK(as_int(run->field("Front", "Door", "knocks")) == 3);
    CHECK(as_int(run->field("Front", "Echoes", "hops")) == 2);
    run->frame(frame_of(0.0F));
    CHECK(as_int(run->field("Front", "Echoes", "hops")) == 3);
}

TEST_CASE("The rate is read when the phase starts", "[interp][frame]") {
    auto run = load("frame_cadence");
    run->start();
    run->set_button("Pause", false, true, false);
    run->frame(frame_of(1.0F / 60.0F));
    CHECK(as_int(run->field("Book", "Log", "fixed")) == 0);
    CHECK(as_int(run->field("Book", "Log", "ticks")) == 1);
    CHECK(as_int(run->field("Book", "Log", "order")) == 1345);
}

TEST_CASE("§8.13: a projection read in the next frame, and two patches of one entry", "[interp][trace][projection]") {
    auto run = load("projections");
    run->start();
    const auto seen = [&run] { return as_int(run->field("N", "Seen", "last")); };
    const auto mark = [&run](const char* field) { return as_int(run->field("N", "Mark", field)); };
    run->activate("tick");
    CHECK(seen() == 0);
    run->activate("render");
    CHECK(mark("glow") == 2);
    CHECK(mark("size") == 7);
    run->activate("tick");
    CHECK(seen() == 27);
    CHECK(mark("glow") == 2);
    run->activate("render");
    CHECK(mark("glow") == 3);
    CHECK(mark("size") == 3);
    run->activate("tick");
    CHECK(seen() == 33);
}

TEST_CASE("A later handler patches a projection and reads its own patch at once", "[interp][projection]") {
    auto run = load("projection_steps");
    run->start();
    run->activate("late_tick");
    CHECK(as_int(run->field("B", "Hot", "level")) == 9);
    CHECK(as_int(run->field("B", "Hot", "steps")) == 2);
    CHECK(as_int(run->field("B", "Note", "within")) == 92);
    CHECK(run->dump().contains("projection_steps.Hot.level = 9\n"));
}

TEST_CASE("A pass that projects what it excludes keeps the rows it started with", "[interp][projection]") {
    auto run = load("projection_steps");
    run->start();
    for (int activation = 1; activation <= 2; ++activation) {
        run->activate("late_tick");
        CHECK(as_int(run->field("A", "Note", "marks")) == activation);
        CHECK(as_int(run->field("B", "Note", "marks")) == activation);
    }
    run->activate("render");
    CHECK(as_int(run->field("A", "Note", "runs")) == 0);
}

TEST_CASE("The producing phase empties the table, and no other phase does", "[interp][projection]") {
    auto run = load("projection_steps");
    run->start();
    const auto flashed = [&run] { return run->carriers("Flash"); };
    run->activate("tick");
    CHECK(flashed() == std::vector{run->entity("A")});
    CHECK(as_int(run->field("A", "Flash", "strength")) == 1);
    run->activate("late_tick");
    run->activate("render");
    run->activate("input");
    CHECK(flashed().size() == 1);
    run->activate("tick");
    CHECK(flashed().empty());
}

TEST_CASE("Destroy drops a projected entry, and a stale target projects nothing", "[interp][projection]") {
    auto run = load("projection_steps");
    run->start();
    run->activate("late_tick");
    CHECK(run->carriers("Hot").size() == 1);
    run->post("Doom");
    run->drain_host();
    CHECK(run->carriers("Hot").empty());
    CHECK_FALSE(run->dump().contains("projection_steps.Hot"));
    run->activate("late_tick");
    CHECK(run->carriers("Hot").empty());
}

TEST_CASE("Each repetition of a periodic phase starts with an empty table", "[interp][projection]") {
    auto run = load("projection_periodic");
    run->start();
    run->frame(frame_of(4.5F / 60.0F));
    CHECK(as_int(run->field("Body", "Step", "n")) == 4);
    CHECK(as_int(run->field("Body", "Step", "seen")) == 2);
    CHECK(run->carriers("Pulse").empty());
    run->frame(frame_of(0.0F));
    CHECK(run->carriers("Pulse").empty());
    run->frame(frame_of(1.0F / 60.0F));
    CHECK(run->carriers("Pulse").size() == 1);
    run->frame(frame_of(0.0F));
    CHECK(run->carriers("Pulse").size() == 1);
}

TEST_CASE("Drawing rules and graphics-only extern rules leave the world unchanged", "[interp][neutral]") {
    auto run = load("neutral_steps");
    run->start();
    const auto durable = [&run] {
        return cactus_test::reference_diff::without_traits(run->dump(),
                                                           {"std.render.picture.DrawnColor", "std.transform.flat.DrawnPose"});
    };
    const auto before = durable();
    run->activate("render");
    CHECK(durable() == before);
    run->activate("tick", Fields{{"dt", Value{0.5F}}});
    CHECK(run->field("Tile", "std.transform.flat.WorldTransform", "position").as<Vector2>().x == 1.0F);
}

TEST_CASE("Extern rules that write and have no reference are rejected with their locations", "[interp][fragment]") {
    const auto run = load_file(fixture_dir() / "outside_externs.cactus");
    INFO(run.diagnostics);
    CHECK(run.interpreter == nullptr);
    CHECK(std::ranges::any_of(cactus_test::reference_diff::lines_of(run.diagnostics), [](const std::string& line) {
        return line.contains("volume.cactus:") && line.contains("an `extern rule` is not supported");
    }));
    CHECK(run.diagnostics.contains("outside_externs.cactus:22: `text.format` of an entity or asset handle"));
    CHECK(run.diagnostics.contains("outside_externs.cactus:28: `text.format` of an entity or asset handle"));
}

TEST_CASE("Asset handles are copied, compared and dumped by name", "[interp][asset]") {
    auto run = load("neutral_steps");
    run->start();
    run->activate("tick");
    const auto dump = run->dump();
    INFO(dump);
    CHECK(dump.contains("neutral_steps.Picked.copy = asset neutral_steps.Ground\n"));
    CHECK(dump.contains("neutral_steps.Picked.empty = none\n"));
    CHECK(run->field("Tile", "Picked", "same").as<bool>());
    CHECK(run->field("Tile", "Picked", "differs").as<bool>());
    CHECK(run->field("Tile", "Picked", "unset").as<bool>());
}

namespace {

struct FlatPose {
    Vector2 position;
    float rotation = 0.0F;
    Vector2 scale;
};

FlatPose flat_pose(const Loaded& run, std::uint64_t entity) {
    const auto* const world = "std.transform.flat.WorldTransform";
    return {.position = run->field(entity, world, "position").as<Vector2>(),
            .rotation = as_float(run->field(entity, world, "rotation")),
            .scale    = run->field(entity, world, "scale").as<Vector2>()};
}

}  // namespace

TEST_CASE("Flat propagation: roots copy, children compose onto their parents", "[interp][propagation]") {
    auto run = load("propagation_flat");
    run->start();
    run->frame(frame_of(1.0F / 60.0F));
    const auto root = flat_pose(run, run->entity("Root"));
    CHECK(root.position.x == 10.0F);
    CHECK(root.rotation == 0.5F);
    CHECK(root.scale.y == 3.0F);

    std::vector<std::uint64_t> below;
    for (const auto entity : run->carriers("std.transform.flat.WorldTransform")) {
        if (run->has(entity, "Parent") && entity != run->entity("UnderBare") && entity != run->entity("UnderFixed")) {
            below.push_back(entity);
        }
    }
    REQUIRE(below.size() == 2);
    const auto child = flat_pose(run, below[0]);
    CHECK(child.position.x == 11.0F);
    CHECK(child.position.y == 2.0F);
    CHECK(child.rotation == 0.75F);
    CHECK(child.scale.x == 1.0F);
    CHECK(child.scale.y == 6.0F);
    const auto leaf = flat_pose(run, below[1]);
    CHECK(leaf.position.x == 111.0F);
    CHECK(leaf.rotation == 0.75F);

    CHECK(flat_pose(run, run->entity("UnderBare")).position.x == 7.0F);
    CHECK(flat_pose(run, run->entity("Fixed")).position.x == -5.0F);
    CHECK(flat_pose(run, run->entity("UnderFixed")).position.x == -4.0F);
    CHECK(flat_pose(run, run->entity("UnderFixed")).position.y == 2.0F);
}

TEST_CASE("Flat propagation: a child follows a parent created after it in the same step", "[interp][propagation]") {
    auto run = load("propagation_flat");
    run->start();
    run->post("Adopt");
    run->drain_host();
    run->frame(frame_of(1.0F / 60.0F));
    CHECK(flat_pose(run, run->entity("Orphan")).position.x == 51.0F);
}

TEST_CASE("Volume propagation matches the runtime bit for bit", "[interp][propagation]") {
    auto run = load("propagation_volume");
    run->start();
    run->frame(frame_of(1.0F / 60.0F));
    const auto* const local = "std.transform.volume.LocalTransform";
    const auto* const world = "std.transform.volume.WorldTransform";
    const auto rotation     = [&run](const char* entity, const char* trait) {
        return run->field(entity, trait, "rotation").as<cactus::runtime::Quat>();
    };
    const auto expected = cactus::runtime::stdlib::math::quat::compose(rotation("Root", world), rotation("Child", local));
    const auto got      = rotation("Child", world);
    const auto bits     = [](float value) { return std::bit_cast<std::uint32_t>(value); };
    CHECK(bits(got.x) == bits(expected.x));
    CHECK(bits(got.y) == bits(expected.y));
    CHECK(bits(got.z) == bits(expected.z));
    CHECK(bits(got.w) == bits(expected.w));
    CHECK(run->field("Child", world, "position").as<Vector3>().y == 2.0F + 0.2F);
    CHECK(run->field("Child", world, "scale").as<Vector3>().x == 2.0F * 0.3F);
}

TEST_CASE("A trait passed to a func reads the entity it came from", "[interp]") {
    auto run = load("trait_arguments");
    run->start();
    run->activate("tick");
    CHECK(as_int(run->field("Hero", "Seen", "own")) == 10);
    CHECK(as_int(run->field("Hero", "Seen", "part")) == 2);
    CHECK(as_int(run->field("Hero", "Seen", "sum")) == 1005);
}

TEST_CASE("MeasureScreen reads the size the host gives", "[interp][screen]") {
    auto run = load("screen_size");
    run->start();
    run->set_screen_size(Vector2{1024.0F, 577.0F});
    run->activate("input");
    const auto size = run->field("std.camera.viewport.Screen", "ScreenSize", "size").as<Vector2>();
    CHECK(size.x == 1024.0F);
    CHECK(size.y == 577.0F);
    run->activate("tick");
    CHECK(as_float(run->field("Panel", "Half", "width")) == 512.0F);
}

TEST_CASE("Known differences: a listed difference passes, a stale entry and an unlisted difference fail",
          "[reference-diff]") {
    namespace diff   = cactus_test::reference_diff;
    const auto known = diff::parse_known("# target\tstep\tnative\tinterpreter\tfinding\n"
                                         "test_a\tframe 3\t#2 m.T.x = 1\t#2 m.T.x = 2\t§10 F7\n"
                                         "test_b\tload\t#1\t#1 m.T\t§10 F8\n");
    REQUIRE(known.size() == 2);

    const auto listed = diff::first_difference("frame 3", "#1\n#2 m.T.x = 1\n", "#1\n#2 m.T.x = 2\n");
    CHECK(diff::judge("test_a", listed, known).passes);

    const auto gone = diff::judge("test_b", std::nullopt, known);
    CHECK_FALSE(gone.passes);
    CHECK(gone.message.contains("no longer occurs"));

    const auto moved = diff::judge("test_a", diff::first_difference("frame 4", "#2 m.T.x = 1", "#2 m.T.x = 2"), known);
    CHECK_FALSE(moved.passes);
    CHECK(moved.message.contains("moved"));

    const auto unlisted = diff::judge("test_c", diff::first_difference("unload", "#1", "#1\n#2"), known);
    CHECK_FALSE(unlisted.passes);
    CHECK(unlisted.message.contains("interpreter: #2"));
    CHECK(unlisted.message.contains("native:      <end>"));

    CHECK(diff::judge("test_c", std::nullopt, known).passes);
}

TEST_CASE("A dump without some traits keeps every other fact", "[interp][known]") {
    CHECK(cactus_test::reference_diff::without_traits("#1\n#1 m.Mark\n#1 m.Marked\n#1 m.T.x = m.Mark.y\n#2\n#2 m.Mark.x = 1\n", {"m.Mark"}) ==
          "#1\n#1 m.Marked\n#1 m.T.x = m.Mark.y\n#2\n");
}

TEST_CASE("A skipped comparison names every rejected construct once, in source order", "[interp][known]") {
    const auto at = [](const char* file, int line, const char* message) {
        cactus::Diagnostic diagnostic{};
        diagnostic.location.filename = file;
        diagnostic.location.line     = line;
        diagnostic.message           = message;
        return diagnostic;
    };
    CHECK(cactus_test::reference_diff::skip_message(
              {at("a.cactus", 9, "`first_hit`"), at("b.cactus", 1, "x"), at("a.cactus", 3, "a state"), at("a.cactus", 9, "`first_hit`")}) ==
          "a.cactus:3: a state\na.cactus:9: `first_hit`\nb.cactus:1: x");

    const auto linked = load_file(fixture_dir() / "outside_fragment.cactus");
    cactus::ErrorReporter errors;
    CHECK(Interpreter::load(*linked.linked.program, errors) == nullptr);
    const auto message = cactus_test::reference_diff::skip_message(errors.diagnostics());
    const auto hit     = message.find("outside_fragment.cactus:62: `first_hit`");
    const auto rule    = message.find("outside_fragment.cactus:101: an `extern rule`");
    CHECK(hit != std::string::npos);
    CHECK(rule != std::string::npos);
    CHECK(hit < rule);
}

TEST_CASE("Stored relation commands apply at their commit positions", "[interp][relations]") {
    auto run = load("stored_relations");
    run->start();
    const auto rows = [&] { return link_rows(*run, "stored_relations.Link"); };
    using Rows      = std::vector<std::string>;
    run->activate("tick");
    CHECK(rows() == Rows{"(#3, #4) 1", "(#4, #5) 2"});
    run->activate("tick");  // a replace keeps its position, a new pair appends
    CHECK(rows() == Rows{"(#3, #4) 5", "(#4, #5) 2", "(#5, #3) 3"});
    run->activate("tick");  // added then removed in one round
    CHECK(rows() == Rows{"(#3, #4) 5", "(#4, #5) 2", "(#5, #3) 3"});
    run->activate("tick");  // remove Link(_, C)
    CHECK(rows() == Rows{"(#3, #4) 5", "(#5, #3) 3"});
    run->activate("tick");  // D was destroyed earlier in the commit
    CHECK(rows() == Rows{"(#3, #4) 5", "(#5, #3) 3"});
    CHECK_FALSE(run->dump().contains("#6"));
    run->activate("tick");  // C loses its end trait
    CHECK(rows() == Rows{"(#3, #4) 5", "(#4, #3) 7"});
    run->activate("tick");  // B is destroyed
    CHECK(rows().empty());
}

TEST_CASE("Row passes, joins, end reads, endpoint limits and tests on the pass snapshot", "[interp][relations]") {
    auto run = load("relation_reads");
    run->start();
    run->activate("tick");
    const auto log = [&](std::string_view field) { return as_int(run->field("Journal", "Log", field)); };
    CHECK(log("rows") == 1234);            // position order, not entity order
    CHECK(log("mixed") == 2413);           // entities, then rows for each
    CHECK(log("ends") == 124);             // r.to[Node].id > r.from[Node].id
    CHECK(log("chain") == 1321323443);     // a.to == b.from, left rows then right rows
    CHECK(log("fork") == 1223313443);      // a.from == b.to
    CHECK(log("picks") == 43);             // one per from, one per to, after order by
    CHECK(log("tests") == 9);              // the adds of earlier tuples are not seen
    CHECK(link_rows(*run, "relation_reads.Link").size() == 7);
}

TEST_CASE("Derived relations are computed from the pass snapshot", "[interp][relations][derived]") {
    auto run = load("derived_reads");
    run->start();
    const auto log = [&](std::string_view field) { return as_int(run->field("Journal", "Log", field)); };
    run->activate("tick");
    CHECK(log("reach") == 16);          // chains plus every Node reaching itself
    CHECK(log("reach_other") == 0);     // no reflexive row without the end trait
    // From A, by next: B gives B (1), D (2) and E (2, a tie won by the older B); C gives C (1);
    // F gives F (a negative cost counts as 0). No (A, A) row.
    CHECK(log("route") == 2142523160);
    CHECK(log("room") == 1224467);
    run->activate("tick");  // Link(C, D) merges two groups under the older root B
    CHECK(log("room") == 1222267);
    run->activate("tick");  // removing it splits them again
    CHECK(log("room") == 1224467);
    CHECK_FALSE(run->dump().contains("derived_reads.Reach("));
}

TEST_CASE("Trait keeps translate to creation-ordered commands and settle in one activation", "[interp][keep]") {
    auto run = load("keep_runs");
    run->start();
    const auto log    = [&](std::string_view field) { return as_int(run->field("Journal", "Log", field)); };
    const auto has    = [&](std::string_view entity, std::string_view trait) { return run->has(run->entity(entity), trait); };
    const auto total  = [&](std::string_view owner) { return as_int(run->field(owner, "Total", "count")); };
    const auto chain  = [&](std::string_view entity) {
        return has(entity, "LowHealth") && has(entity, "Weak") && has(entity, "Doomed");
    };
    run->activate("tick");
    CHECK(chain("Old"));  // three keep rules, one per depth, in one activation
    CHECK_FALSE(has("New", "LowHealth"));
    CHECK(log("seq") == 1);
    CHECK(total("P1") == 2);
    CHECK(total("P2") == 0);  // `if true` keeps a group with no rows
    CHECK(has("P2", "Empty"));
    CHECK_FALSE(has("P1", "Empty"));
    CHECK(has("P1", "Holding"));
    CHECK_FALSE(has("P2", "Holding"));
    CHECK(log("totals_added") == 2);

    run->activate("tick");
    CHECK_FALSE(has("Old", "LowHealth"));
    CHECK_FALSE(has("Old", "Weak"));
    CHECK_FALSE(has("Old", "Doomed"));
    CHECK(chain("New"));
    CHECK(log("seq") == 121);  // §8.11: the older entity's removal is delivered first
    CHECK(total("P1") == 1);
    CHECK(total("P2") == 1);
    CHECK_FALSE(has("P2", "Empty"));
    CHECK(has("P2", "Holding"));
    CHECK(log("totals_added") == 2);  // a rewrite fires nothing

    run->activate("tick");  // a paused keeper keeps what it kept
    CHECK(chain("New"));
    CHECK(log("seq") == 121);
}

TEST_CASE("Relation keeps add in tuple order, rewrite in place and drop the rest", "[interp][keep][relations]") {
    auto run = load("relation_keep_runs");
    run->start();
    using Rows      = std::vector<std::string>;
    const auto next = [&] { return link_rows(*run, "relation_keep_runs.Next"); };
    const auto at   = [&] { return link_rows(*run, "relation_keep_runs.At"); };
    run->activate("tick");
    CHECK(next() == Rows{"(#3, #4) 1", "(#3, #5) 4", "(#4, #5) 3"});
    CHECK(at() == Rows{"(#6, #8) 2"});
    run->activate("tick");  // new field values keep their positions
    CHECK(next() == Rows{"(#3, #4) 1", "(#3, #5) 2", "(#4, #5) 1"});
    run->activate("tick");  // new pairs append in tuple order; the winner changes
    CHECK(next() == Rows{"(#4, #5) 1", "(#4, #3) 2", "(#5, #3) 1"});
    CHECK(at() == Rows{"(#6, #7) 2"});
    run->activate("tick");  // A is destroyed before the keep's adds apply; the same winner is rewritten
    CHECK(next() == Rows{"(#4, #5) 1"});
    CHECK(at() == Rows{"(#6, #7) 1"});
}

TEST_CASE("Relation keeps follow stored rows that churn", "[interp][keep][relations]") {
    auto run = load("relation_churn");
    run->start();
    for (int frame = 0; frame < 120; ++frame) {
        run->frame(frame_of(1.0F / 60.0F));
    }
    CHECK_FALSE(link_rows(*run, "relation_churn.Back").empty());
}

TEST_CASE("A `when:` of a rule without a selection reads enum members", "[interp]") {
    auto run = load("when_enum");
    run->start();
    run->activate("tick");
    run->activate("input");
    CHECK(as_int(run->field("Settings", "Control", "hits")) == 11);
}

namespace {

using cactus::interp::HostCommand;
using cactus::interp::HostCommandKind;
using cactus::interp::HostEdit;

std::uint64_t rank_of(const Loaded& run, std::string_view name) {
    const auto entities = run->entities();
    const auto found    = std::ranges::find(entities, run->entity(name), &cactus::interp::EntityView::identity);
    REQUIRE(found != entities.end());
    return found->rank;
}

int journal(const Loaded& run, std::string_view field) {
    return as_int(run->field("Journal", "Log", field));
}

HostCommand add_trait(std::uint64_t rank, std::string trait, Fields fields = {}) {
    return HostCommand{.kind = HostCommandKind::Add, .rank = rank, .trait = std::move(trait), .fields = std::move(fields)};
}

HostCommand set_fields(std::uint64_t rank, std::string trait, Fields fields) {
    return HostCommand{.kind = HostCommandKind::Set, .rank = rank, .trait = std::move(trait), .fields = std::move(fields)};
}

HostCommand remove_trait(std::uint64_t rank, std::string trait) {
    return HostCommand{.kind = HostCommandKind::Remove, .rank = rank, .trait = std::move(trait)};
}

HostCommand add_row(std::uint64_t from, std::uint64_t to, Fields fields) {
    return HostCommand{.kind     = HostCommandKind::AddRow,
                       .rank     = from,
                       .fields   = std::move(fields),
                       .relation = "Link",
                       .to_rank  = to};
}

}  // namespace

TEST_CASE("§8.12: a host edit behind a waiting host event", "[interp][trace][host-edit]") {
    auto run = load("host_edits");
    run->start();
    run->post("Ping");
    run->submit(HostEdit{add_trait(rank_of(run, "Torch"), "Burning")});
    CHECK_FALSE(run->has(run->entity("Torch"), "Burning"));
    run->drain_host();
    CHECK(run->has(run->entity("Torch"), "Burning"));
    CHECK(journal(run, "seq") == 21);  // the add's cascade runs in its own activation
    CHECK(as_int(run->field("Journal", "Counter", "n")) == 1);

    auto reversed = load("host_edits");
    reversed->start();
    reversed->submit(HostEdit{add_trait(rank_of(reversed, "Torch"), "Burning")});
    reversed->post("Ping");
    reversed->drain_host();
    CHECK(journal(reversed, "seq") == 12);
}

TEST_CASE("A host replace and a host set fire nothing; a host remove fires", "[interp][host-edit]") {
    auto run = load("host_edits");
    run->start();
    const auto added = journal(run, "added");
    CHECK(added == 2);  // startup arrival of Torch and Stone
    run->submit(HostEdit{add_trait(rank_of(run, "Torch"), "Tile", Fields{{"kind", Value{7}}, {"weight", Value{4}}})});
    run->submit(HostEdit{set_fields(rank_of(run, "Stone"), "Tile", Fields{{"weight", Value{9}}})});
    run->drain_host();
    CHECK(as_int(run->field("Torch", "Tile", "kind")) == 7);
    CHECK(as_int(run->field("Torch", "Tile", "weight")) == 4);
    CHECK(as_int(run->field("Stone", "Tile", "weight")) == 9);
    CHECK(journal(run, "added") == added);
    CHECK(journal(run, "removed") == 0);

    run->submit(HostEdit{remove_trait(rank_of(run, "Stone"), "Tile")});
    run->drain_host();
    CHECK_FALSE(run->has(run->entity("Stone"), "Tile"));
    CHECK(journal(run, "removed") == 1);
}

TEST_CASE("A host edit's commands apply in order: add then remove fires nothing", "[interp][host-edit]") {
    auto run = load("host_edits");
    run->start();
    run->submit(HostEdit{add_trait(rank_of(run, "Stone"), "Mark"), remove_trait(rank_of(run, "Stone"), "Mark")});
    run->drain_host();
    CHECK_FALSE(run->has(run->entity("Stone"), "Mark"));
    CHECK(journal(run, "added") == 2);
    CHECK(journal(run, "removed") == 0);

    run->submit(HostEdit{set_fields(rank_of(run, "Torch"), "Tile", Fields{{"weight", Value{1}}}),
                         add_trait(rank_of(run, "Torch"), "Tile", Fields{{"kind", Value{1}}, {"weight", Value{8}}})});
    run->drain_host();
    CHECK(as_int(run->field("Torch", "Tile", "weight")) == 8);  // the add replaces the set's value
}

TEST_CASE("A host edit and a host event keep their submit order", "[interp][host-edit]") {
    auto run = load("host_edits");
    run->start();
    run->post("Ping");
    run->submit(HostEdit{set_fields(rank_of(run, "Journal"), "Counter", Fields{{"n", Value{5}}})});
    run->drain_host();
    CHECK(as_int(run->field("Journal", "Counter", "n")) == 5);
}

TEST_CASE("Illegal host edits are rejected before any of it runs", "[interp][host-edit]") {
    auto run = load("host_edits");
    run->start();
    const auto before = run->dump();
    try {
        run->submit(HostEdit{set_fields(rank_of(run, "Torch"), "Tile", Fields{{"weight", Value{3}}}),
                             set_fields(rank_of(run, "Torch"), "Tile", Fields{{"kind", Value{3}}})});
        FAIL("a let write was accepted");
    } catch (const std::invalid_argument& error) {
        CHECK(std::string(error.what()).contains("add"));
    }
    CHECK_THROWS_AS(run->submit(HostEdit{add_trait(rank_of(run, "Torch"), "Nothing")}), std::invalid_argument);
    CHECK_THROWS_AS(run->submit(HostEdit{set_fields(rank_of(run, "Torch"), "Tile", Fields{{"depth", Value{1}}})}),
                    std::invalid_argument);
    CHECK_THROWS_AS(run->submit(HostEdit{add_trait(99, "Mark")}), std::invalid_argument);
    run->drain_host();
    CHECK(run->dump() == before);

    auto kept = load("keep_runs");
    kept->start();
    CHECK_THROWS_AS(kept->submit(HostEdit{add_trait(rank_of(kept, "Old"), "LowHealth")}), std::invalid_argument);
    CHECK_THROWS_AS(kept->submit(HostEdit{remove_trait(rank_of(kept, "Old"), "LowHealth")}), std::invalid_argument);

    auto kept_rows = load("relation_keep_runs");
    kept_rows->start();
    auto next = add_row(rank_of(kept_rows, "A"), rank_of(kept_rows, "B"), {});
    next.relation = "Next";
    CHECK_THROWS_AS(kept_rows->submit(HostEdit{next}), std::invalid_argument);

    auto routes = load("route_churn");
    routes->start();
    auto reach = add_row(rank_of(routes, "Goal"), rank_of(routes, "Goal"), {});
    reach.relation = "Reach";
    CHECK_THROWS_AS(routes->submit(HostEdit{reach}), std::invalid_argument);
    auto walk = reach;
    walk.relation = "Walk";
    CHECK_NOTHROW(routes->submit(HostEdit{walk}));
}

TEST_CASE("Host edits on states follow the declared arrows", "[interp][host-edit][state]") {
    auto run = load("host_edit_states");
    run->start();
    const auto grunt  = rank_of(run, "Grunt");
    const auto before = run->dump();
    CHECK_THROWS_AS(run->submit(HostEdit{add_trait(grunt, "Mode.Attacking")}), std::invalid_argument);
    CHECK_THROWS_AS(run->submit(HostEdit{add_trait(grunt, "Mode")}), std::invalid_argument);
    CHECK_THROWS_AS(run->submit(HostEdit{remove_trait(grunt, "Mode.Idle")}), std::invalid_argument);
    CHECK_THROWS_AS(run->submit(HostEdit{add_trait(grunt, "Board")}), std::invalid_argument);  // a container trait
    run->drain_host();
    CHECK(run->dump() == before);

    // Each command starts from the variant the one before it leaves.
    run->submit(HostEdit{add_trait(grunt, "Mode.Chasing"), add_trait(grunt, "Mode.Attacking")});
    run->drain_host();
    CHECK(run->has(run->entity("Grunt"), "Mode.Attacking"));
    CHECK(as_int(run->field("Journal", "Log", "seq")) == 36);  // 5 at load; Idle left; Chasing was only passed through
    run->submit(HostEdit{remove_trait(grunt, "Mode"), add_trait(grunt, "Mode.Attacking")});
    run->submit(HostEdit{add_trait(grunt, "Mode.Down"), add_trait(grunt, "Mode.Chasing")});
    run->drain_host();
    CHECK(run->has(run->entity("Grunt"), "Mode.Down"));
}

TEST_CASE("A host edit out of range changes nothing", "[interp][host-edit][range]") {
    auto run = load("host_edit_states");
    run->start();
    const auto spot = [&](int x) {
        return Fields{{"board", Value{cactus::interp::EntityValue{.issue = run->entity("Small")}}}, {"x", Value{x}}};
    };
    const auto before = run->dump();
    run->submit(HostEdit{add_trait(rank_of(run, "Grunt"), "Spot", spot(2))});
    run->drain_host();
    CHECK(run->dump() == before);
    run->submit(HostEdit{add_trait(rank_of(run, "Grunt"), "Spot", spot(0))});
    run->drain_host();
    CHECK(as_int(run->field("Grunt", "Spot", "x")) == 0);
}

TEST_CASE("Host edits add and remove stored relation rows", "[interp][host-edit][relations]") {
    auto run = load("host_edits");
    run->start();
    using Rows = std::vector<std::string>;
    run->submit(HostEdit{add_row(rank_of(run, "Torch"), rank_of(run, "Stone"), Fields{{"w", Value{3}}}), add_row(rank_of(run, "Stone"), rank_of(run, "Torch"), Fields{{"w", Value{4}}})});
    run->drain_host();
    const auto torch = "#" + std::to_string(rank_of(run, "Torch"));
    const auto stone = "#" + std::to_string(rank_of(run, "Stone"));
    CHECK(link_rows(*run, "host_edits.Link") == Rows{"(" + torch + ", " + stone + ") 3", "(" + stone + ", " + torch + ") 4"});
    run->submit(HostEdit{HostCommand{.kind = HostCommandKind::RemoveRow, .rank = rank_of(run, "Torch"), .relation = "Link", .to_rank = rank_of(run, "Stone")}});
    run->drain_host();
    CHECK(link_rows(*run, "host_edits.Link") == Rows{"(" + stone + ", " + torch + ") 4"});

    const auto rows = run->rows("Link");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].from == run->entity("Stone"));
    CHECK(rows[0].to == run->entity("Torch"));
    CHECK(as_int(rows[0].values.at(0).second) == 4);
}

TEST_CASE("The host lists entities with ranks, origins and traits", "[interp][host-edit]") {
    auto run = load("host_edits");
    run->start();
    run->post("Grow");
    run->drain_host();
    const auto entities = run->entities();
    REQUIRE(entities.size() >= 5);
    for (std::size_t at = 0; at < entities.size(); ++at) {
        CHECK(entities[at].rank == at + 1);
    }
    const auto& torch = entities.at(rank_of(run, "Torch") - 1);
    CHECK(torch.identity == run->entity("Torch"));
    CHECK(torch.origin == "host_edits.Torch");
    CHECK(torch.traits == std::vector<std::string>{"host_edits.Node", "host_edits.Tile"});
    const auto& lane = entities[entities.size() - 2];  // spawned last, then its child
    CHECK(lane.origin == "host_edits.Lane");
    CHECK(lane.traits == std::vector<std::string>{"host_edits.Node", "host_edits.Tile"});
    CHECK(as_int(run->field(lane.identity, "Tile", "weight")) == 2);
    CHECK(entities.back().origin == "host_edits.Lane/Pennant");
    CHECK(entities.back().traits == std::vector<std::string>{"host_edits.Flag", "std.core.Parent"});

    std::vector<std::string> origins;
    for (const auto& origin : run.linked.program->reachability.origins) {
        origins.push_back(cactus::canonical_node_string(origin.node));
    }
    for (const auto& entity : entities) {
        CHECK(std::ranges::contains(origins, entity.origin));
    }
    CHECK(run->dump() == run->dump());
}

namespace {

Loaded load_example(const std::string& relative) {
    auto run = load_file(std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / "examples" / relative);
    INFO(run.diagnostics);
    REQUIRE(run.interpreter != nullptr);
    run->start();
    return run;
}

Value order(int index, std::string member) {
    return Value{cactus::interp::EnumValue{
        .enum_id = cactus::make_symbol_id(cactus::SymbolKind::Enum, "exclusive_states", "Order"),
        .index   = index,
        .member  = std::move(member)}};
}

// The two orders of one tick on `name`, in command order.
void command(const Loaded& run, std::string_view name, const Value& first, const Value& second) {
    run->submit(HostEdit{set_fields(rank_of(run, name), "Orders", Fields{{"first", first}, {"second", second}})});
    run->drain_host();
    run->activate("tick", Fields{{"dt", Value{0.1F}}});
}

bool is_alive(const Loaded& run, std::uint64_t entity) {
    return std::ranges::contains(run->entities(), entity, &cactus::interp::EntityView::identity);
}

std::uint64_t handle(const Loaded& run, std::string_view entity, std::string_view trait, std::string_view field) {
    return run->field(entity, trait, field).as<cactus::interp::EntityValue>().issue;
}

}  // namespace

TEST_CASE("A trait match runs the first arm its entity matches", "[interp][match]") {
    auto run = load("matches");
    run->start();
    run->activate("tick");
    const auto probe = [&](std::string_view name, std::string_view field) { return as_int(run->field(name, "Probe", field)); };
    CHECK(probe("SeesOgre", "arm") == 1);  // both Boss and Enemy match
    CHECK(as_int(run->field("Ogre", "Boss", "stage")) == 1);
    CHECK(as_int(run->field("Ogre", "Enemy", "hits")) == 0);
    CHECK(probe("SeesRat", "arm") == 2);
    CHECK(as_int(run->field("Rat", "Enemy", "hits")) == 10);
    CHECK(probe("SeesThorn", "arm") == 3);
    CHECK(probe("SeesThorn", "open") == 3);
    CHECK(probe("SeesStone", "arm") == 0);
    CHECK(probe("SeesStone", "open") == -1);
    CHECK(probe("SeesGhost", "arm") == -1);  // a stale handle takes no arm, `_` included
    CHECK(probe("SeesOgre", "lit") == 7);
    CHECK(probe("SeesThorn", "lit") == 0);
    CHECK(probe("SeesGhost", "lit") == -1);
}

TEST_CASE("A value match compares enums, ints and bools", "[interp][match]") {
    auto run = load("matches");
    run->start();
    run->activate("tick");
    const auto value = [&](std::string_view name, std::string_view field) { return as_int(run->field(name, "Values", field)); };
    CHECK(value("Stone", "by_mode") == 1);
    CHECK(value("Runner", "by_mode") == 3);
    CHECK(value("Stone", "by_count") == 10);
    CHECK(value("Runner", "by_count") == 20);
    CHECK(value("Stone", "by_flag") == 2);
    CHECK(value("Runner", "by_flag") == 1);
    CHECK(value("Stone", "chosen") == 100);
    CHECK(value("Runner", "chosen") == 200);
    CHECK(value("Stone", "called") == 1);  // a match in a func, with a return in each arm
    CHECK(value("Runner", "called") == 3);
    CHECK(value("Stone", "later") == 1);  // a return in an arm leaves the handler
    CHECK(value("Runner", "later") == 12);
}

TEST_CASE("A lifecycle trigger binds the live value, or the value it lost", "[interp][lifecycle-binding]") {
    auto run = load("matches");
    run->start();
    run->activate("tick");
    CHECK(as_int(run->field("Log", "Fuel", "caught")) == 3);
    CHECK(as_int(run->field("Log", "Burning", "damage")) == 4);
    run->activate("tick");
    CHECK_FALSE(run->has(run->entity("Log"), "Burning"));
    CHECK(as_int(run->field("Log", "Fuel", "last")) == 4);
}

TEST_CASE("§8.14: a final variant absorbs the round, and a failing child stops its spawn", "[interp][trace][state][range]") {
    auto run = load("states_and_ranges");
    run->start();
    const auto orc = run->entity("Orc");
    CHECK(run->has(orc, "EnemyMode"));
    CHECK(run->has(orc, "EnemyMode.Idle"));
    CHECK_FALSE(is_alive(run, run->entity("Early")));  // its board was not live yet
    CHECK_FALSE(is_alive(run, run->entity("Stray")));
    CHECK(run->dump().contains("states_and_ranges.Log.missing = none\n"));

    run->activate("tick");
    CHECK_FALSE(run->has(orc, "EnemyMode.Idle"));
    CHECK_FALSE(run->has(orc, "EnemyMode.Chasing"));
    CHECK_FALSE(run->has(orc, "EnemyMode.Attacking"));
    CHECK(as_int(run->field("Orc", "EnemyMode.Dying", "elapsed")) == 5);
    CHECK(as_int(run->field("Journal", "Log", "seq")) == 195);  // Idle left, Dying entered, one Row arrived
    CHECK(is_alive(run, handle(run, "Journal", "Log", "good")));
    CHECK_FALSE(is_alive(run, handle(run, "Journal", "Log", "bad")));
    CHECK(run->carriers("Row").size() == 1);
    CHECK(run->carriers("Cell").size() == 1);
    const auto rank = "#" + std::to_string(rank_of(run, "Orc"));
    CHECK(run->dump().contains(rank + " states_and_ranges.EnemyMode state 3\n" + rank +
                               " states_and_ranges.EnemyMode.index = 3\n" + rank +
                               " states_and_ranges.EnemyMode.Dying.elapsed = 5\n"));

    run->activate("tick");  // a final variant is neither entered again nor removed
    CHECK(as_int(run->field("Orc", "EnemyMode.Dying", "elapsed")) == 5);
    CHECK(as_int(run->field("Journal", "Log", "seq")) == 195);
    run->activate("tick");  // `set` still applies, and names only one field
    CHECK(as_int(run->field("Orc", "EnemyMode.Dying", "elapsed")) == 8);
    CHECK(as_int(run->field("Orc", "EnemyMode.Dying", "cause")) == 9);
    run->activate("tick");
    CHECK_FALSE(is_alive(run, orc));
}

TEST_CASE("Entities start in a variant, and a slot selects every carrier", "[interp][state]") {
    auto run = load_example("exclusive_states.cactus");
    CHECK(run->has(run->entity("Grunt"), "EnemyMode.Idle"));
    CHECK(run->has(run->entity("Boss"), "EnemyMode.Chasing"));
    CHECK_FALSE(run->has(run->entity("Boss"), "EnemyMode.Idle"));
    CHECK_FALSE(run->has(run->entity("Drifter"), "EnemyMode"));
    CHECK(run->carriers("EnemyMode").size() == 2);
    run->activate("tick", Fields{{"dt", Value{0.1F}}});
    const auto log = [&](std::string_view name, std::string_view field) { return as_int(run->field(name, "Log", field)); };
    CHECK(log("Grunt", "arm") == 1);
    CHECK(log("Grunt", "code") == 10);
    CHECK(log("Boss", "arm") == 2);
    CHECK(log("Boss", "code") == 20);
    CHECK(log("Boss", "chase_ticks") == 1);
    CHECK(log("Drifter", "stateless_ticks") == 1);
    CHECK(log("Grunt", "stateless_ticks") == 0);
}

TEST_CASE("A transition swaps the variant, and a round nets out", "[interp][state]") {
    auto run         = load_example("exclusive_states.cactus");
    const auto stay  = order(0, "Stay");
    const auto idle  = order(1, "Idle");
    const auto chase = order(2, "Chase");
    const auto fight = order(3, "Attack");
    const auto die   = order(4, "Die");
    const auto leave = order(5, "Leave");
    const auto log   = [&](std::string_view field) { return as_int(run->field("Grunt", "Log", field)); };
    const auto in    = [&](std::string_view variant) { return run->has(run->entity("Grunt"), "EnemyMode." + std::string(variant)); };

    SECTION("removed before added") {
        command(run, "Grunt", chase, stay);
        CHECK(in("Chasing"));
        CHECK_FALSE(in("Idle"));
        CHECK(log("idle_left_at") == 1);
        CHECK(log("chasing_added_at") == 2);
        CHECK(run->field("Grunt", "Log", "hunted_hero").as<bool>());
    }
    SECTION("only the variants before and after the round fire") {
        command(run, "Grunt", chase, fight);
        CHECK(in("Attacking"));
        CHECK(log("idle_left") == 1);
        CHECK(log("attacking_added") == 1);
        CHECK(log("chasing_added") == 0);
        CHECK(log("chasing_left") == 0);
    }
    SECTION("a round trip fires nothing") {
        const auto entered = log("idle_added");
        command(run, "Grunt", chase, idle);
        CHECK(in("Idle"));
        CHECK(log("idle_left") == 0);
        CHECK(log("idle_added") == entered);
    }
    SECTION("a final variant wins over a later command, and stays") {
        command(run, "Grunt", die, fight);
        CHECK(in("Dying"));
        CHECK(log("dying_added") == 1);
        CHECK(log("attacking_added") == 0);
        command(run, "Grunt", leave, chase);
        CHECK(in("Dying"));
        CHECK(log("dying_added") == 1);
    }
    SECTION("remove drops the state with its variant") {
        command(run, "Boss", leave, stay);
        CHECK_FALSE(run->has(run->entity("Boss"), "EnemyMode"));
        CHECK(as_int(run->field("Boss", "Log", "chasing_left")) == 1);
        command(run, "Drifter", idle, stay);
        CHECK(run->has(run->entity("Drifter"), "EnemyMode.Idle"));
        CHECK(as_int(run->field("Drifter", "Log", "idle_added")) == 1);
    }
    SECTION("a match arm writes the variant it binds") {
        command(run, "Grunt", fight, stay);
        run->activate("tick", Fields{{"dt", Value{0.1F}}});
        CHECK(log("arm") == 3);
        CHECK(as_float(run->field("Grunt", "EnemyMode.Attacking", "windup")) < 0.3F);
    }
}

TEST_CASE("A ranged value is checked where it is made", "[interp][range]") {
    auto run         = load_example("stdlib-fixtures/ranged_fields.cactus");
    const auto alive = [&](std::string_view field) { return is_alive(run, handle(run, "Recorder", "Log", field)); };
    CHECK(is_alive(run, run->entity("Placed")));
    CHECK_FALSE(is_alive(run, run->entity("Stray")));
    CHECK(alive("good"));
    CHECK_FALSE(alive("too_far"));
    CHECK_FALSE(alive("below"));
    CHECK_FALSE(alive("orphan"));
    CHECK_FALSE(alive("wrong_container"));
    CHECK(alive("fresh_cell"));  // its volume was spawned earlier in the commit
    CHECK_FALSE(alive("fresh_too_far"));
    CHECK(alive("good_row"));
    CHECK_FALSE(alive("bad_row"));
    CHECK(run->carriers("Arrived").size() == run->carriers("Cell").size());
    CHECK(as_int(run->field("Kept", "Level", "value")) == 1);
    CHECK(as_int(run->field("Raised", "Level", "value")) == 2);
    run->activate("tick");
    CHECK(as_int(run->field("Kept", "Probe", "glow")) == -1);  // the projection made nothing
    CHECK(as_int(run->field("Raised", "Probe", "glow")) == 2);
    CHECK_FALSE(alive("fresh_volume"));
    CHECK(alive("fresh_cell"));  // a destroyed container keeps its cells
    run->activate("tick");
    CHECK_FALSE(alive("after_destroy"));
}

TEST_CASE("A keep run checks each kept value by itself", "[interp][range][keep]") {
    auto run = load("range_keeps");
    run->start();
    const auto set = [&](std::string_view entity, const std::string& trait, const Fields& fields) {
        run->submit(HostEdit{set_fields(rank_of(run, entity), trait, fields)});
        run->drain_host();
    };
    const auto kept  = [&](std::string_view trait) { return run->has(run->entity("Solo"), trait); };
    const auto level = [&] { return as_int(run->field("Solo", "Level", "value")); };
    set("Journal", "Log", Fields{{"driven", Value{false}}});
    run->activate("tick");
    CHECK(level() == 1);
    CHECK(run->carriers("Level").size() == 11);
    CHECK_FALSE(run->has(run->entity("North"), "Crowd"));  // four units on a board of four
    set("Solo", "Unit", Fields{{"n", Value{4}}});
    run->activate("tick");
    CHECK(level() == 1);
    CHECK_FALSE(kept("High"));
    CHECK(kept("Star"));
    set("Solo", "Unit", Fields{{"n", Value{2}}, {"x", Value{3}}});
    run->activate("tick");
    CHECK(level() == 2);
    CHECK(kept("High"));
    CHECK(as_int(run->field("Solo", "Place", "x")) == 1);
    set("Solo", "Unit", Fields{{"away", Value{true}}, {"n", Value{9}}});
    run->activate("tick");
    CHECK_FALSE(kept("Level"));
    CHECK(as_int(run->field("Journal", "Log", "last_level")) == 2);
    set("Solo", "Unit", Fields{{"away", Value{false}}});
    run->activate("tick");
    CHECK_FALSE(kept("Level"));  // a newcomer outside the range
    set("Solo", "Unit", Fields{{"x", Value{2}}, {"fresh", Value{true}}});
    run->activate("tick");
    CHECK(as_int(run->field("Solo", "Place", "x")) == 2);  // its board was spawned earlier in the commit
}

TEST_CASE("A clamped value is projected when it is complete", "[interp][clamped]") {
    auto run        = load("clamped_keeps");
    const auto fill = [&](std::string_view entity) { return as_int(run->field(entity, "Pot", "fill")); };
    run->start();
    CHECK(fill("Declared") == 100);
    CHECK_FALSE(is_alive(run, run->entity("Stray")));
    CHECK(fill("Small") == 5);
    CHECK(fill("Large") == 100);
    const auto carried = [&](int cap, int held) {
        return std::ranges::any_of(run->carriers("Pot"), [&](std::uint64_t pot) {
            return as_int(run->field(pot, "Pot", "cap")) == cap && as_int(run->field(pot, "Pot", "fill")) == held;
        });
    };
    CHECK(carried(90, 60));
    CHECK(carried(80, 70));  // a child node, from a template argument
    for (int frame = 0; frame < 6; ++frame) {
        run->activate("tick");
    }
    CHECK(as_int(run->field("Seen", "Probe", "glow")) == 3);
    CHECK(as_int(run->field("Unseen", "Probe", "glow")) == -1);  // the projection made nothing
    CHECK_FALSE(run->has(run->entity("Crossed"), "Span"));
    CHECK(run->carriers("Span").size() == 1);

    SECTION("a host `add`") {
        run->submit(HostEdit{add_trait(rank_of(run, "Small"), "Pot", Fields{{"cap", Value{300}}})});
        run->submit(HostEdit{add_trait(rank_of(run, "Large"), "Pot", Fields{{"cap", Value{7}}})});
        run->submit(HostEdit{add_trait(rank_of(run, "Crossed"), "Span", Fields{{"lo", Value{5}}, {"hi", Value{1}}})});
        run->drain_host();
        CHECK(fill("Small") == 100);
        CHECK(fill("Large") == 7);
        CHECK_FALSE(run->has(run->entity("Crossed"), "Span"));
    }
}

TEST_CASE("A keep run projects clamped fields and skips crossed bounds", "[interp][clamped][keep]") {
    auto run = load("clamped_keeps");
    run->start();
    const auto set = [&](std::string_view entity, const std::string& trait, const Fields& fields) {
        run->submit(HostEdit{set_fields(rank_of(run, entity), trait, fields)});
        run->drain_host();
        run->activate("tick");
    };
    const auto band = [&](std::string_view field) { return as_int(run->field("Solo", "Band", field)); };
    set("Journal", "Log", Fields{{"driven", Value{false}}});
    CHECK(band("value") == 1);
    set("Solo", "Unit", Fields{{"n", Value{7}}, {"hi", Value{5}}});
    CHECK(as_int(run->field("Solo", "Level", "value")) == 4);
    CHECK(band("value") == 5);
    CHECK(as_int(run->field("Solo", "Star", "points")) == 4);
    set("Solo", "Unit", Fields{{"lo", Value{6}}, {"n", Value{0}}});
    CHECK(as_int(run->field("Solo", "Level", "value")) == 0);
    CHECK(band("lo") == 0);
    CHECK(band("value") == 5);
}

TEST_CASE("Sums into a clamped field are projected once, and a read changes nothing", "[interp][clamped]") {
    auto run = load("sums_and_places");
    run->start();
    run->activate("tick");
    CHECK(as_float(run->field("Boiler", "Seen", "heat")) == 10.0F);
    CHECK(as_float(run->field("Boiler", "Tank", "heat")) == 9.0F);
    CHECK(as_int(run->field("Boiler", "Seen", "count")) == 10);
    CHECK(as_int(run->field("Boiler", "Tank", "count")) == 9);
    CHECK(run->field("Boiler", "Seen", "left").as<cactus::Duration>() == cactus::duration_from_seconds(10.0F));
    CHECK(run->field("Boiler", "Tank", "left").as<cactus::Duration>() == cactus::duration_from_seconds(9.0F));
    CHECK(as_int(run->field("Boiler", "Seen", "full")) == 5);
    CHECK(as_int(run->field("Boiler", "Tank", "full")) == 5);  // no minimum
    CHECK(as_int(run->field("Rewritten", "Reset", "seen")) == 5);
    CHECK(as_int(run->field("Rewritten", "Tank", "count")) == 5);
}

TEST_CASE("Positions, conversions and the pointer are read from the world and the host", "[interp][input]") {
    auto run = load("sums_and_places");
    run->start();
    run->set_mouse_position(Vector2{30.0F, 40.0F});
    run->activate("tick");
    const auto place = [&](std::string_view field) { return run->field("Board", "Places", field); };
    CHECK(place("flat").as<Vector2>().y == 4.0F);
    CHECK(place("volume").as<Vector3>().z == 6.0F);
    CHECK(place("none").as<Vector2>().x == 0.0F);
    CHECK(as_float(place("length")) == 7.0F);
    CHECK(place("mouse").as<Vector2>().x == 30.0F);
    CHECK(place("mouse").as<Vector2>().y == 40.0F);
    CHECK(as_float(place("steer")) == 0.0F);
    CHECK(as_float(place("ratio")) == 1.5F);
    CHECK(place("wait").as<cactus::Duration>() == cactus::duration_from_seconds(1.5F));
}

TEST_CASE("A single trait keeps one carrier", "[interp][single]") {
    auto run         = load_existing("singleton_departure.cactus");
    const auto frame = [&](std::string_view carrier) {
        run->activate("tick");
        CHECK(run->carriers("Terrain") == std::vector{run->entity(carrier)});
    };
    run->start();
    frame("Plot");  // detached before its owner goes
    frame("Other");
    frame("Other");
    frame("Third");
    frame("Heir");
    CHECK_FALSE(is_alive(run, run->entity("Third")));
    run->activate("tick");
    REQUIRE(run->carriers("Terrain").size() == 1);
    CHECK(as_int(run->field(run->carriers("Terrain").front(), "Terrain", "size")) == 9);

    // The host's `add` meets the same check.
    const auto carrier = run->carriers("Terrain").front();
    run->submit(HostEdit{add_trait(rank_of(run, "Recorder"), "Terrain", {})});
    run->drain_host();
    CHECK(run->carriers("Terrain") == std::vector{carrier});
}

TEST_CASE("A refused spawn makes nothing, and the first accepted one wins", "[interp][single]") {
    auto run = load_file(std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / "examples" / "singleton_traits.cactus");
    INFO(run.diagnostics);
    REQUIRE(run.interpreter != nullptr);
    run->start();
    const auto made = [&](std::string_view entity, std::string_view trait, std::string_view field) {
        return run->field(entity, trait, field).as<cactus::interp::EntityValue>().issue;
    };
    run->activate("tick");
    CHECK_FALSE(is_alive(run, made("Recorder", "Log", "second")));
    for (int step = 2; step <= 8; ++step) {
        run->activate("tick");
        CHECK(run->carriers("Terrain").size() == 1);
    }
    const auto holder = made("Recorder", "Log", "holder");
    CHECK(is_alive(run, holder));
    CHECK_FALSE(run->has(holder, "Terrain"));  // its child carries it
    for (int step = 9; step <= 11; ++step) {
        run->activate("tick");
    }
    CHECK(run->carriers("Terrain") == std::vector{made("SeedA", "Seed", "made")});
    CHECK_FALSE(is_alive(run, made("SeedB", "Seed", "made")));
}

TEST_CASE("Walks reach every level, also below a younger parent", "[interp][tree-walks]") {
    auto run = load_existing("tree_walks_runtime.cactus");
    run->start();
    const auto seen = [&run](const auto& identity, const std::string& field) {
        return as_int(run->field(identity, "Seen", field));
    };
    int frame = 0;
    for (const auto& expected : tree_walk_test::expected_frames()) {
        INFO("frame " << ++frame);
        run->activate("tick");
        run->activate("late_tick");
        tree_walk_test::Entries entries;
        for (const auto& identity : run->carriers("Seen")) {
            entries[as_int(run->field(identity, "Node", "bit"))] = {seen(identity, "depth"),
                                                                    seen(identity, "path"),
                                                                    seen(identity, "total"),
                                                                    seen(identity, "height"),
                                                                    seen(identity, "share")};
        }
        CHECK(entries == expected);
    }
}

TEST_CASE("A handler that names a destroyed or stripped entity does not run", "[interp][named-entity]") {
    auto run = load_file(std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / "examples" / "named_entity_access.cactus");
    INFO(run.diagnostics);
    REQUIRE(run.interpreter != nullptr);
    run->start();
    run->activate("tick");
    const auto passes = as_int(run->field("Switch", "Probe", "match_passes"));
    const auto stats  = as_int(run->field("Switch", "Probe", "stats_passes"));

    SECTION("destroyed") {
        run->submit(HostEdit{set_fields(rank_of(run, "Switch"), "Control", Fields{{"destroy_game", Value{true}}})});
        run->drain_host();
        run->activate("tick");
        REQUIRE(std::ranges::none_of(run->entities(), [&](const auto& entity) {
            return entity.identity == run->entity("Game");
        }));
        run->activate("tick");
        CHECK(as_int(run->field("Switch", "Probe", "match_passes")) == passes + 1);
        CHECK(as_int(run->field("Switch", "Probe", "stats_passes")) == stats + 1);
    }
    SECTION("its trait removed") {
        run->submit(HostEdit{set_fields(rank_of(run, "Switch"), "Control", Fields{{"strip_match", Value{true}}})});
        run->drain_host();
        run->activate("tick");
        run->activate("tick");
        CHECK(as_int(run->field("Switch", "Probe", "match_passes")) == passes + 1);
        CHECK(as_int(run->field("Switch", "Probe", "stats_passes")) == stats + 2);
    }
    SECTION("destroyed, then read in the same pass") {
        run->submit(HostEdit{set_fields(rank_of(run, "Switch"), "Control", Fields{{"destroy_then_read", Value{true}}})});
        run->drain_host();
        run->activate("tick");
        run->activate("tick");
        CHECK(as_int(run->field("Switch", "Control", "read_after_destroy")) == 0);
    }
}
