// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#ifndef CACTUS_INCREMENTAL_CHECK
#error "this test runs every keep in check mode"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <string>
#include <vector>

namespace {

namespace game    = cactus_gen::range_keeps;
namespace backend = cactus::runtime::entt_backend;

struct World {
    entt::registry registry;

    static const auto& slots() {
        return cactus_gen::detail::generated_named_slots().range_keeps;
    }

    explicit World(bool driven = false) {
        cactus_headless_test::init_and_load(registry);
        registry.patch<game::Log>(slots().Journal, [&](game::Log& log) { log.driven = driven; });
        tick();
        backend::clear_runtime_faults();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    // Changes Solo and runs one tick.
    template <typename Change>
    void solo(const Change& change) {
        registry.patch<game::Unit>(slots().Solo, change);
        tick();
    }

    [[nodiscard]] const game::Log& log() const {
        return registry.get<game::Log>(slots().Journal);
    }

    template <typename Trait>
    [[nodiscard]] const Trait* kept() const {
        return registry.try_get<Trait>(slots().Solo);
    }

    [[nodiscard]] bool high() const {
        return registry.all_of<game::High>(slots().Solo);
    }

    // The faults of the delta keeps; the reduced one runs whole, so it reports a lasting fault again.
    [[nodiscard]] static std::vector<std::string> faults() {
        std::vector<std::string> texts;
        for (const auto& fault : backend::runtime_faults()) {
            const auto text = backend::describe_range_fault(fault);
            if (!text.starts_with("Crowd.")) {
                texts.push_back(text);
            }
        }
        return texts;
    }
};

}  // namespace

TEST_CASE("range keeps: a failing value leaves the carrier's old one", "[runtime][rule-keep][range]") {
    World world;
    REQUIRE(world.kept<game::Level>() != nullptr);
    REQUIRE(world.kept<game::Level>()->value == 1);
    const auto seq = world.log().seq;
    world.solo([](game::Unit& unit) { unit.n = 4; });
    CHECK(world.kept<game::Level>()->value == 1);
    CHECK_FALSE(world.high());
    CHECK(world.kept<game::Star>() != nullptr);
    CHECK(world.log().seq == seq);
    CHECK(World::faults() == std::vector<std::string>{"Level.value = 4 is outside range(0, 4)"});

    SECTION("a still tick reports nothing") {
        const auto count = backend::runtime_fault_count();
        world.tick();
        world.tick();
        CHECK(backend::runtime_fault_count() == count);
        CHECK(world.kept<game::Level>()->value == 1);
    }
    SECTION("a value back in range is written, and its readers follow") {
        world.solo([](game::Unit& unit) { unit.n = 2; });
        CHECK(world.kept<game::Level>()->value == 2);
        CHECK(world.high());
        CHECK(World::faults().size() == 1);
    }
    SECTION("a row that ends removes the trait with the value it held") {
        world.solo([](game::Unit& unit) { unit.away = true; });
        CHECK(world.kept<game::Level>() == nullptr);
        CHECK(world.log().last_level == 1);
    }
}

TEST_CASE("range keeps: a failing newcomer gets no trait and no trigger", "[runtime][rule-keep][range]") {
    World world;
    world.solo([](game::Unit& unit) { unit.away = true; });
    REQUIRE(world.kept<game::Level>() == nullptr);
    REQUIRE(world.kept<game::Place>() == nullptr);
    const auto adds = world.log().adds;
    world.solo([](game::Unit& unit) {
        unit.away = false;
        unit.n    = 9;
        unit.x    = 3;
    });
    CHECK(world.kept<game::Level>() == nullptr);
    CHECK(world.kept<game::Place>() == nullptr);
    CHECK(world.log().adds == adds);
    CHECK(World::faults() == std::vector<std::string>{"Level.value = 9 is outside range(0, 4)",
                                                      "Place.x = 3 is outside range(0, 3)"});
    world.solo([](game::Unit& unit) {
        unit.n = 2;
        unit.x = 2;
    });
    REQUIRE(world.kept<game::Level>() != nullptr);
    CHECK(world.kept<game::Level>()->value == 2);
    REQUIRE(world.kept<game::Place>() != nullptr);
    CHECK(world.kept<game::Place>()->x == 2);
    CHECK(world.log().adds == adds + 3);  // Level, Place and High
}

TEST_CASE("range keeps: a destroyed container leaves values and stops new ones", "[runtime][rule-keep][range]") {
    World world;
    REQUIRE(world.kept<game::Place>() != nullptr);
    world.registry.patch<game::Board>(World::slots().Hall, [](game::Board& board) { board.doomed = true; });
    world.tick();
    world.tick();
    REQUIRE_FALSE(world.registry.valid(World::slots().Hall));
    REQUIRE(world.kept<game::Place>() != nullptr);
    CHECK(world.kept<game::Place>()->x == 1);

    SECTION("a new value fails") {
        world.solo([](game::Unit& unit) { unit.x = 2; });
        REQUIRE(world.kept<game::Place>() != nullptr);
        CHECK(world.kept<game::Place>()->x == 1);
    }
    SECTION("the same value fails for a recipient that returns") {
        world.solo([](game::Unit& unit) { unit.away = true; });
        REQUIRE(world.kept<game::Place>() == nullptr);
        const auto adds = world.log().adds;
        world.solo([](game::Unit& unit) { unit.away = false; });
        CHECK(world.kept<game::Place>() == nullptr);
        CHECK(world.log().adds == adds + 1);  // Level only
    }
}

TEST_CASE("range keeps: a container spawned in the keep's activation counts", "[runtime][rule-keep][range]") {
    World world;
    world.solo([](game::Unit& unit) {
        unit.fresh = true;
        unit.x     = 2;
    });
    const auto* place = world.kept<game::Place>();
    REQUIRE(place != nullptr);
    CHECK(place->x == 2);
    CHECK(place->board != World::slots().Hall);
    CHECK(place->board == world.registry.get<game::Unit>(World::slots().Solo).board);
    CHECK(World::faults().empty());
}

TEST_CASE("range keeps: a reduced keep checks its aggregate", "[runtime][rule-keep][range]") {
    World world;
    const auto north = World::slots().North;
    REQUIRE_FALSE(world.registry.all_of<game::Crowd>(north));  // four units on a board of four
    for (const auto [entity, unit] : world.registry.view<game::Unit>().each()) {
        if (unit.id == 0) {
            world.registry.patch<game::Unit>(entity, [](game::Unit& value) { value.zone = 9; });
        }
    }
    world.tick();
    REQUIRE(world.registry.all_of<game::Crowd>(north));
    CHECK(world.registry.get<game::Crowd>(north).n == 3);
    world.solo([](game::Unit& unit) { unit.zone = 0; });
    CHECK(world.registry.get<game::Crowd>(north).n == 3);
}

TEST_CASE("range keeps: the seeded driver never stores a value outside its range",
          "[runtime][rule-keep][range][churn]") {
    World world(true);
    int outside = 0;
    for (int frame = 0; frame < 120; ++frame) {
        world.tick();
        for (const auto [entity, level] : world.registry.view<game::Level>().each()) {
            outside += level.value < 0 || level.value >= 4 ? 1 : 0;
        }
        for (const auto [entity, near] : world.registry.view<game::Near>().each()) {
            outside += near.slot < 0 || near.slot >= 3 ? 1 : 0;
        }
        for (const auto [entity, place] : world.registry.view<game::Place>().each()) {
            const auto* board = world.registry.try_get<game::Board>(place.board);
            outside += place.x < 0 || (board != nullptr && place.x >= board->size) ? 1 : 0;
        }
    }
    CHECK(outside == 0);
    CHECK(world.log().adds > 50);
    CHECK(world.log().removes > 50);
    CHECK(backend::runtime_fault_count() > 50);
}

// Leaves the scheduler mid-commit, so it runs last.
TEST_CASE("range keeps: check mode finds a missed change only when its value passes", "[runtime][rule-keep][range]") {
    World world;
    // Without the host-write check, the direct writes reach the keep check.
    backend::host_write_check() = nullptr;
    auto& unit = world.registry.get<game::Unit>(World::slots().Solo);
    unit.x     = 9;
    CHECK_NOTHROW(world.tick());
    CHECK(World::faults().empty());
    unit.x = 0;
    REQUIRE_THROWS_WITH(world.tick(),
                        Catch::Matchers::ContainsSubstring("range_keeps.PlaceFact") &&
                            Catch::Matchers::ContainsSubstring("stale values"));
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
