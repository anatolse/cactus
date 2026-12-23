// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.

#include "linked_program.hpp"
#include "reference_diff_host.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <string>

namespace diff   = cactus_test::reference_diff;
namespace interp = cactus::interp;

namespace {

void set_seed_variable(const char* value) {
#ifdef _WIN32
    REQUIRE(_putenv_s(diff::kSeedVariable, value) == 0);
#else
    REQUIRE(setenv(diff::kSeedVariable, value, 1) == 0);
#endif
}

std::filesystem::path fixtures() {
    return std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / "tests" / "fixtures";
}

cactus_test::LinkedProgram linked(const std::filesystem::path& source) {
    cactus_test::ProgramPipeline pipeline(std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "reference_diff_host" /
                                          source.stem());
    auto program = pipeline.build(source, {source.parent_path()});
    INFO(program.describe());
    REQUIRE(program.program.has_value());
    REQUIRE_FALSE(program.has_errors());
    return program;
}

// host_edit_rules.cactus as it loads: A, B and P, with their declared values.
diff::WorldView rules_world() {
    const auto tile = [](int kind, int weight, int mode, const char* member) {
        return interp::Fields{{"kind", interp::Value{kind}},
                              {"weight", interp::Value{weight}},
                              {"mode",
                               interp::Value{interp::EnumValue{
                                   .enum_id = cactus::make_symbol_id(cactus::SymbolKind::Enum, "host_edit_rules", "Phase"),
                                   .index   = mode,
                                   .member  = member}}}};
    };
    const auto aim = [](std::uint64_t target) {
        return interp::Fields{{"target", interp::Value{interp::EntityValue{.issue = target}}}};
    };
    const auto health = [](float current) { return interp::Fields{{"current", interp::Value{current}}}; };
    diff::WorldView world;
    world.entities.push_back(diff::ViewEntity{
        .rank   = 1,
        .origin = "host_edit_rules.A",
        .traits = {"host_edit_rules.Aim", "host_edit_rules.Crown", "host_edit_rules.Health",
                   "host_edit_rules.Node", "host_edit_rules.Tile"},
        .values = {{"host_edit_rules.Aim", aim(0)},
                   {"host_edit_rules.Crown", {}},
                   {"host_edit_rules.Health", health(10.0F)},
                   {"host_edit_rules.Node", {}},
                   {"host_edit_rules.Tile", tile(1, 2, 0, "Calm")}}});
    world.entities.push_back(diff::ViewEntity{
        .rank   = 2,
        .origin = "host_edit_rules.B",
        .traits = {"host_edit_rules.Aim", "host_edit_rules.Health", "host_edit_rules.Node", "host_edit_rules.Tile"},
        .values = {{"host_edit_rules.Aim", aim(1)},
                   {"host_edit_rules.Health", health(100.0F)},
                   {"host_edit_rules.Node", {}},
                   {"host_edit_rules.Tile", tile(3, 5, 1, "Alert")}}});
    world.entities.push_back(diff::ViewEntity{.rank   = 3,
                                              .origin = "host_edit_rules.P",
                                              .traits = {"host_edit_rules.Node", "host_edit_rules.Player"},
                                              .values = {{"host_edit_rules.Node", {}}}});
    world.rows["host_edit_rules.Owns"] = {};
    return world;
}

// Runs `frames` frames, applying each edit to the world, and calls `check` with each edit and the world before it.
template <typename Check>
std::vector<interp::HostEdit> run(diff::HostEditGenerator& generator, int frames, Check check) {
    auto world = rules_world();
    std::vector<interp::HostEdit> edits;
    for (int frame = 0; frame < frames; ++frame) {
        auto edit = generator.before_frame(frame, world);
        check(edit, world);
        diff::apply_to(world, edit, generator.facts());
        edits.push_back(std::move(edit));
    }
    return edits;
}

std::vector<interp::HostEdit> run(diff::HostEditGenerator& generator, int frames) {
    return run(generator, frames, [](const interp::HostEdit&, const diff::WorldView&) {});
}

bool same_edits(const std::vector<interp::HostEdit>& a, const std::vector<interp::HostEdit>& b) {
    const auto text = [](const std::vector<interp::HostEdit>& edits) {
        std::string all;
        for (const auto& edit : edits) {
            all += diff::describe(edit, [](std::uint64_t id) { return std::to_string(id); }) + "|";
        }
        return all;
    };
    return text(a) == text(b);
}

}  // namespace

TEST_CASE("Host edits: the same seed gives the same edits", "[reference-diff-host]") {
    const auto program = linked(fixtures() / "host_edit_rules.cactus");
    const auto facts   = diff::host_facts(*program.program);
    diff::HostEditGenerator first(facts, 42);
    diff::HostEditGenerator second(facts, 42);
    diff::HostEditGenerator other(facts, 43);
    const auto edits = run(first, 400);
    CHECK(same_edits(edits, run(second, 400)));
    CHECK_FALSE(same_edits(edits, run(other, 400)));
    CHECK(edits[0].empty());
    CHECK(edits[1].empty());
    CHECK(std::ranges::count_if(edits, [](const auto& edit) { return !edit.empty(); }) > 50);
    CHECK(std::ranges::all_of(edits, [](const auto& edit) { return edit.size() <= 3; }));
}

TEST_CASE("Host edits: the environment seed overrides the name seed", "[reference-diff-host]") {
    CHECK(diff::fnv1a("") == 0xCBF29CE484222325ULL);
    CHECK(diff::fnv1a("a") == 0xAF63DC4C8601EC8CULL);
    diff::SplitMix64 rng(0);
    CHECK(rng.next() == 0xE220A8397B1DCDAFULL);
    set_seed_variable("");
    CHECK(diff::seed_for("test_x") == diff::fnv1a("test_x"));
    set_seed_variable("12345");
    CHECK(diff::seed_for("test_x") == 12345);
    set_seed_variable("");
}

TEST_CASE("Host edits stay within what the compiler relies on", "[reference-diff-host]") {
    const auto program = linked(fixtures() / "host_edit_rules.cactus");
    const auto facts   = diff::host_facts(*program.program);
    REQUIRE(facts.structural);
    CHECK_FALSE(facts.traits.contains("host_edit_rules.LowHealth"));  // kept
    CHECK_FALSE(facts.traits.contains("host_edit_rules.Lit"));        // projected
    CHECK_FALSE(facts.relations.contains("host_edit_rules.Linked"));  // derived
    CHECK(facts.traits.at("host_edit_rules.Crown").single);
    CHECK(facts.relations.at("host_edit_rules.Owns").from_one);

    std::set<std::string> kinds;
    for (std::uint64_t seed = 1; seed <= 20; ++seed) {
        diff::HostEditGenerator generator(facts, seed);
        (void)run(generator, 120, [&](const interp::HostEdit& edit, const diff::WorldView& before) {
            auto world = before;
            for (const auto& command : edit) {
                kinds.insert(std::to_string(static_cast<int>(command.kind)) + command.trait + command.relation);
                CHECK(command.trait != "host_edit_rules.LowHealth");
                CHECK(command.trait != "host_edit_rules.Lit");
                CHECK(command.relation != "host_edit_rules.Linked");
                if (command.kind == interp::HostCommandKind::Set) {
                    CHECK_FALSE(std::ranges::contains(command.fields, std::string("kind"), &interp::Fields::value_type::first));
                }
                diff::apply_to(world, command, facts);
                // Every entity's traits stay reachable for its origin; a single trait keeps one carrier.
                std::size_t crowns = 0;
                for (const auto& entity : world.entities) {
                    CHECK(diff::reachable(facts, entity.origin, entity.traits));
                    CHECK_FALSE((entity.traits.contains("host_edit_rules.Player") &&
                                 entity.traits.contains("host_edit_rules.Tile")));
                    crowns += entity.traits.contains("host_edit_rules.Crown") ? 1 : 0;
                }
                CHECK(crowns <= 1);
                // A `one` from end has at most one row.
                std::map<std::uint64_t, int> owned;
                for (const auto& row : world.rows["host_edit_rules.Owns"]) {
                    CHECK(++owned[row.from] == 1);
                }
            }
        });
    }
    CHECK(kinds.contains("1host_edit_rules.Crown"));  // the crown moves, through a remove, then an add
    CHECK(kinds.contains("3host_edit_rules.Owns"));
    CHECK(kinds.contains("4host_edit_rules.Owns"));
}

TEST_CASE("Host edit values are copied from another carrier or shifted a little", "[reference-diff-host]") {
    const auto program = linked(fixtures() / "host_edit_rules.cactus");
    const auto facts   = diff::host_facts(*program.program);
    int copies         = 0;
    for (std::uint64_t seed = 1; seed <= 20; ++seed) {
        diff::HostEditGenerator generator(facts, seed);
        (void)run(generator, 120, [&](const interp::HostEdit& edit, const diff::WorldView& before) {
            auto work = before;  // a value is shifted from the edit's working copy, and copied from `before`
            for (const auto& command : edit) {
                const auto applied = work;
                diff::apply_to(work, command, generator.facts());
                if (command.trait != "host_edit_rules.Tile" || command.kind == interp::HostCommandKind::Remove) {
                    continue;
                }
                const auto own = std::ranges::find(applied.entities, command.rank, &diff::ViewEntity::rank);
                std::vector<interp::Fields> others;
                for (const auto& entity : before.entities) {
                    if (entity.rank != command.rank && entity.values.contains(command.trait)) {
                        others.push_back(entity.values.at(command.trait));
                    }
                }
                if (command.kind == interp::HostCommandKind::Add) {
                    // The whole value of one other carrier.
                    CHECK(std::ranges::any_of(others, [&](const interp::Fields& fields) {
                        return std::ranges::equal(fields, command.fields, [](const auto& a, const auto& b) {
                            return a.first == b.first && interp::values_equal(a.second, b.second);
                        });
                    }));
                    continue;
                }
                const auto& [name, value] = command.fields.front();
                if (name != "weight" || own == applied.entities.end() || !own->values.contains(command.trait)) {
                    continue;
                }
                const auto current = diff::field_of(own->values.at(command.trait), name)->as<int>();
                const bool copied  = std::ranges::any_of(
                    others, [&](const interp::Fields& fields) { return diff::field_of(fields, name)->as<int>() == value.as<int>(); });
                const auto step = std::abs(value.as<int>() - current);
                CHECK((copied || (step >= 1 && step <= 3)));
                copies += copied ? 1 : 0;
            }
        });
    }
    CHECK(copies > 0);
}

TEST_CASE("Host edits: without reachability facts only fields are set", "[reference-diff-host]") {
    const auto program = linked(fixtures() / "host_edit_rules.cactus");
    auto facts         = diff::host_facts(*program.program);
    facts.structural   = false;
    diff::HostEditGenerator generator(facts, 7);
    const auto edits = run(generator, 400);
    std::size_t commands = 0;
    for (const auto& edit : edits) {
        for (const auto& command : edit) {
            CHECK(command.kind == interp::HostCommandKind::Set);
            ++commands;
        }
    }
    CHECK(commands > 0);
}

TEST_CASE("Host edits: the world view of an interpreter run", "[reference-diff-host]") {
    const auto program = linked(fixtures() / "interp" / "host_edits.cactus");
    cactus::ErrorReporter errors;
    const auto interpreter = interp::Interpreter::load(*program.program, errors);
    REQUIRE(interpreter != nullptr);
    interpreter->start();
    const auto facts = diff::host_facts(*program.program);
    const auto view  = diff::view_of(*interpreter, facts);
    const auto torch = std::ranges::find(view.entities, "host_edits.Torch", &diff::ViewEntity::origin);
    REQUIRE(torch != view.entities.end());
    CHECK(torch->traits.contains("host_edits.Tile"));
    CHECK(diff::field_of(torch->values.at("host_edits.Tile"), "weight")->as<int>() == 2);
    CHECK(view.rows.contains("host_edits.Link"));
    for (const auto& entity : view.entities) {
        CHECK(diff::reachable(facts, entity.origin, entity.traits));
    }
}

TEST_CASE("Host edits on states and ranged traits stay legal", "[reference-diff-host]") {
    const auto program = linked(fixtures() / "interp" / "host_edit_states.cactus");
    const auto facts   = diff::host_facts(*program.program);
    const std::set<std::pair<std::string, std::string>> arrows{
        {"Idle", "Chasing"}, {"Idle", "Down"},      {"Chasing", "Idle"},   {"Chasing", "Attacking"},
        {"Chasing", "Down"}, {"Attacking", "Idle"}, {"Attacking", "Down"}};
    const std::string mode = "host_edit_states.Mode";
    const auto variant_of  = [&](const diff::ViewEntity& entity) -> std::string {
        std::string held;
        for (const auto& trait : entity.traits) {
            if (trait.starts_with(mode + ".")) {
                CHECK(held.empty());
                held = trait.substr(mode.size() + 1);
            }
        }
        CHECK(held.empty() != entity.traits.contains(mode));
        return held;
    };
    std::set<std::string> moves;
    int spots  = 0;
    int failed = 0;
    int sets   = 0;
    for (std::uint64_t seed = 1; seed <= 40; ++seed) {
        cactus::ErrorReporter errors;
        const auto interpreter = interp::Interpreter::load(*program.program, errors);
        REQUIRE(interpreter != nullptr);
        interpreter->start();
        diff::HostEditGenerator generator(facts, seed);
        for (int step = 0; step < 40; ++step) {
            auto world      = diff::view_of(*interpreter, facts);
            const auto edit = generator.edit(world);
            for (std::size_t index = 0; index < edit.size(); ++index) {
                const auto& command = edit[index];
                const auto entity   = std::ranges::find(world.entities, command.rank, &diff::ViewEntity::rank);
                const auto from     = variant_of(*entity);
                const bool adds     = command.kind == interp::HostCommandKind::Add;
                CHECK_FALSE((adds && (command.trait == "host_edit_states.Board" || command.trait == mode)));
                CHECK_FALSE((command.kind == interp::HostCommandKind::Remove && command.trait.starts_with(mode + ".")));
                if (adds && command.trait.starts_with(mode + ".")) {
                    const auto to = command.trait.substr(mode.size() + 1);
                    CHECK((from.empty() || from == "Down" || from == to || arrows.contains({from, to})));
                    moves.insert(from + ">" + to);
                }
                if (adds && command.trait == "host_edit_states.Spot") {
                    ++spots;
                    CHECK(index + 1 == edit.size());
                }
                sets += command.kind == interp::HostCommandKind::Set && command.trait.starts_with(mode + ".") ? 1 : 0;
                diff::apply_to(world, command, facts);
                CHECK(diff::reachable(facts, entity->origin, entity->traits));
            }
            interpreter->submit(edit);
            interpreter->drain_host();
            const auto after = diff::view_of(*interpreter, facts);
            for (const auto& entity : after.entities) {
                const auto expected = std::ranges::find(world.entities, entity.rank, &diff::ViewEntity::rank);
                const auto same     = [&](const std::string& trait) {
                    return entity.traits.contains(trait) == expected->traits.contains(trait) &&
                           (!entity.traits.contains(trait) || trait != "host_edit_states.Spot" ||
                            interp::values_equal(*diff::field_of(entity.values.at(trait), "x"),
                                                 *diff::field_of(expected->values.at(trait), "x")));
                };
                failed += same("host_edit_states.Spot") ? 0 : 1;
                CHECK(variant_of(entity) == variant_of(*expected));
            }
        }
    }
    CHECK(moves.contains("Idle>Chasing"));
    CHECK(moves.contains(">Chasing"));
    CHECK(sets > 0);
    CHECK(spots > 20);
    CHECK(failed > 0);
    CHECK(failed < spots);
}

TEST_CASE("Host edits: a program without states and ranges keeps its edit sequence", "[reference-diff-host]") {
    const auto program = linked(fixtures() / "host_edit_rules.cactus");
    diff::HostEditGenerator generator(diff::host_facts(*program.program), 42);
    std::string text;
    for (const auto& edit : run(generator, 400)) {
        text += diff::describe(edit, [](std::uint64_t id) { return std::to_string(id); }) + "|";
    }
    CHECK(diff::fnv1a(text) == 0x783B6C0C52C5F530ULL);
}

namespace {

// The edits of one interpreter run of host_edits.cactus, seeded like the harness seeds a test target.
std::string interpreter_run_edits(const cactus::DecoratedProgram& program, std::string_view target) {
    cactus::ErrorReporter errors;
    const auto interpreter = interp::Interpreter::load(program, errors);
    REQUIRE(interpreter != nullptr);
    interpreter->start();
    diff::HostEditGenerator generator(diff::host_facts(program), diff::seed_for(target));
    std::string text;
    for (int frame = 1; frame <= 120; ++frame) {
        if (frame >= diff::HostEditGenerator::kFirstEditFrame && generator.edits_before(frame)) {
            const auto edit = generator.edit(diff::view_of(*interpreter, generator.facts()));
            text += std::to_string(frame) + ":\n" + diff::describe(edit, [](std::uint64_t id) { return std::to_string(id); });
            interpreter->submit(edit);
        }
        interpreter->drain_host();
        interpreter->frame(interp::Fields{{"dt", interp::Value{1.0F / 60.0F}}});
    }
    return text;
}

}  // namespace

TEST_CASE("Host edits: a run with the reported seed replays the same edits", "[reference-diff-host]") {
    const auto program = linked(fixtures() / "interp" / "host_edits.cactus");
    set_seed_variable("");
    const auto by_name = interpreter_run_edits(*program.program, "test_host_edits_headless_behavior");
    CHECK_FALSE(by_name.empty());
    CHECK(by_name == interpreter_run_edits(*program.program, "test_host_edits_headless_behavior"));

    const auto reported = std::to_string(diff::fnv1a("test_host_edits_headless_behavior"));
    set_seed_variable(reported.c_str());
    CHECK(interpreter_run_edits(*program.program, "another_target") == by_name);
    set_seed_variable("7");
    CHECK(interpreter_run_edits(*program.program, "test_host_edits_headless_behavior") != by_name);
    set_seed_variable("");
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
