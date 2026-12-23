// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "interp_sides.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace game    = cactus_gen::host_edit_states;
namespace backend = cactus::runtime::entt_backend;
namespace interp  = cactus::interp;

using cactus_test::Sides;

namespace {

const auto& slots() {
    return cactus_gen::detail::generated_named_slots().host_edit_states;
}

cactus_test::BothEdits add(std::uint64_t rank, const std::string& trait) {
    return {.native      = {{.kind = backend::HostCommand::Kind::Add, .rank = rank, .trait = trait}},
            .interpreted = {{.kind = interp::HostCommandKind::Add, .rank = rank, .trait = trait}}};
}

cactus_test::BothEdits remove(std::uint64_t rank, const std::string& trait) {
    return {.native      = {{.kind = backend::HostCommand::Kind::Remove, .rank = rank, .trait = trait}},
            .interpreted = {{.kind = interp::HostCommandKind::Remove, .rank = rank, .trait = trait}}};
}

}  // namespace

TEST_CASE("A host edit moves a state natively as a handler does", "[runtime][host-edit][state]") {
    Sides sides;
    REQUIRE(sides.native_dump() == sides.interpreted_dump());
    const auto grunt = sides.rank(slots().Grunt);
    const auto dump  = [&] { return sides.native_dump(); };
    const auto line  = "#" + std::to_string(grunt) + " host_edit_states.Mode";

    sides.apply(add(grunt, "host_edit_states.Mode.Chasing"));
    CHECK(dump().contains(line + " state 1\n"));
    CHECK_FALSE(dump().contains(line + ".Idle\n"));
    CHECK(sides.registry().get<game::Log>(slots().Journal).seq == 255);  // 5 at load, then Idle left, then Chasing entered
    CHECK(dump() == sides.interpreted_dump());

    sides.apply(remove(grunt, "host_edit_states.Mode"));
    CHECK_FALSE(dump().contains(line));
    CHECK(dump() == sides.interpreted_dump());

    sides.apply(add(grunt, "host_edit_states.Mode.Down"));
    sides.apply(add(grunt, "host_edit_states.Mode.Idle"));
    sides.apply(remove(grunt, "host_edit_states.Mode"));
    CHECK(dump().contains(line + " state 3\n"));
    CHECK(dump() == sides.interpreted_dump());
}

TEST_CASE("A host edit out of range does nothing natively", "[runtime][host-edit][range]") {
    Sides sides;
    const auto grunt = sides.rank(slots().Grunt);
    const auto small = sides.rank(slots().Small);
    const auto place = [&](int x) {
        const auto board = sides.interpreter().identity(small);
        sides.apply({.native      = {{.kind   = backend::HostCommand::Kind::Add,
                                      .rank   = grunt,
                                      .trait  = "host_edit_states.Spot",
                                      .fields = {{"board", backend::EntityRank{small}}, {"x", std::int64_t{x}}}}},
                     .interpreted = {{.kind   = interp::HostCommandKind::Add,
                                      .rank   = grunt,
                                      .trait  = "host_edit_states.Spot",
                                      .fields = {{"board", interp::Value{interp::EntityValue{.issue = board}}},
                                                 {"x", interp::Value{x}}}}}});
    };
    const auto before = sides.native_dump();
    const auto faults = backend::runtime_faults().size();
    place(2);
    REQUIRE(backend::runtime_faults().size() == faults + 1);
    CHECK(backend::describe_range_fault(backend::runtime_faults().back()).starts_with("Spot.x = 2 is outside range("));
    CHECK(sides.native_dump() == before);
    CHECK(sides.native_dump() == sides.interpreted_dump());
    place(0);
    CHECK(sides.registry().get<game::Spot>(slots().Grunt).x == 0);
    CHECK(sides.native_dump() == sides.interpreted_dump());
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
