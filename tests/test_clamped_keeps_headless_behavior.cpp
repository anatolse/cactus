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

namespace game    = cactus_gen::clamped_keeps;
namespace backend = cactus::runtime::entt_backend;

struct World {
    entt::registry registry;

    static const auto& slots() {
        return cactus_gen::detail::generated_named_slots().clamped_keeps;
    }

    explicit World(bool driven = false) {
        backend::clear_runtime_faults();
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

    [[nodiscard]] int level() const {
        REQUIRE(kept<game::Level>() != nullptr);
        return kept<game::Level>()->value;
    }

    [[nodiscard]] game::Band band() const {
        REQUIRE(kept<game::Band>() != nullptr);
        return *kept<game::Band>();
    }

    // The faults of the keeps; the projection of Glow reports its crossed bounds every tick.
    [[nodiscard]] static std::vector<std::string> faults() {
        std::vector<std::string> texts;
        for (const auto& fault : backend::runtime_faults()) {
            const auto text = backend::describe_range_fault(fault);
            if (!text.starts_with("Glow.")) {
                texts.push_back(text);
            }
        }
        return texts;
    }
};

}  // namespace

TEST_CASE("clamped keeps: a carrier's value is moved to the bound", "[runtime][rule-keep][clamped]") {
    World world;
    REQUIRE(world.level() == 1);
    world.solo([](game::Unit& unit) { unit.n = 3; });
    CHECK(world.level() == 3);
    const auto adds    = world.log().adds;
    const auto removes = world.log().removes;
    world.solo([](game::Unit& unit) { unit.n = 7; });
    CHECK(world.level() == 4);
    CHECK(world.registry.all_of<game::High>(World::slots().Solo));  // its reader sees the moved value
    CHECK(world.log().adds == adds + 1);                            // High
    CHECK(world.log().removes == removes);
    CHECK(World::faults().empty());

    SECTION("a still tick changes nothing, and check mode is silent") {
        const auto seq = world.log().seq;
        CHECK_NOTHROW(world.tick());
        CHECK_NOTHROW(world.tick());
        CHECK(world.level() == 4);
        CHECK(world.log().seq == seq);
    }
    SECTION("another value beyond the same bound fires nothing") {
        const auto seq = world.log().seq;
        world.solo([](game::Unit& unit) { unit.n = 9; });
        CHECK(world.level() == 4);
        CHECK(world.log().seq == seq);
    }
    SECTION("removal binds the moved value") {
        world.solo([](game::Unit& unit) { unit.away = true; });
        CHECK(world.kept<game::Level>() == nullptr);
        CHECK(world.log().last_level == 4);
    }
}

TEST_CASE("clamped keeps: a newcomer's value is moved to the bound", "[runtime][rule-keep][clamped]") {
    World world;
    world.solo([](game::Unit& unit) { unit.away = true; });
    REQUIRE(world.kept<game::Level>() == nullptr);
    world.solo([](game::Unit& unit) {
        unit.away = false;
        unit.n    = -2;
    });
    CHECK(world.level() == 0);
    CHECK(world.log().added_level == 0);
    CHECK_NOTHROW(world.tick());
    CHECK(World::faults().empty());
}

TEST_CASE("clamped keeps: float and duration fields, one side and NaN", "[runtime][rule-keep][clamped]") {
    World world;
    const auto give = [&](float part, float whole) {
        world.solo([&](game::Unit& unit) {
            unit.part  = part;
            unit.whole = whole;
        });
    };
    CHECK(world.kept<game::Warm>()->heat == 0.5F);
    CHECK(world.kept<game::Cool>()->heat == 0.5F);
    give(8.0F, 1.0F);
    CHECK(world.kept<game::Warm>()->heat == 8.0F);
    CHECK(world.kept<game::Cool>()->heat == 0.75F);
    give(-8.0F, 1.0F);
    CHECK(world.kept<game::Warm>()->heat == 0.25F);
    CHECK(world.kept<game::Cool>()->heat == -8.0F);
    give(0.0F, 0.0F);
    CHECK(world.kept<game::Warm>()->heat == 0.25F);
    CHECK(world.kept<game::Cool>()->heat == 0.75F);
    CHECK_NOTHROW(world.tick());

    const auto second = world.kept<game::Wait>()->left.units;
    world.solo([](game::Unit& unit) { unit.n = 7; });
    CHECK(world.kept<game::Wait>()->left.units == 3 * second);
    world.solo([](game::Unit& unit) { unit.n = -7; });
    CHECK(world.kept<game::Wait>()->left.units == 0);
}

TEST_CASE("clamped keeps: bounds come from the same run's value", "[runtime][rule-keep][clamped]") {
    World world;
    world.solo([](game::Unit& unit) {
        unit.hi = 10;
        unit.n  = 9;
    });
    CHECK(world.band().value == 9);
    world.solo([](game::Unit& unit) { unit.hi = 5; });
    CHECK(world.band().hi == 5);
    CHECK(world.band().value == 5);
    world.solo([](game::Unit& unit) { unit.hi = 10; });
    CHECK(world.band().value == 9);
}

TEST_CASE("clamped keeps: crossed bounds leave the recipient unchanged", "[runtime][rule-keep][clamped]") {
    World world;
    const auto others = world.registry.view<game::Band>().size();
    const auto cross  = [](game::Unit& unit) {
        unit.lo = 5;
        unit.hi = 1;
        unit.n  = 2;
    };

    SECTION("a carrier keeps its values") {
        const auto seq = world.log().seq;
        world.solo(cross);
        CHECK(world.band().lo == 0);
        CHECK(world.band().hi == 3);
        CHECK(world.band().value == 1);
        CHECK(world.level() == 2);
        CHECK(world.log().seq == seq);
        REQUIRE(World::faults().size() == 1);
        CHECK_THAT(World::faults().front(), Catch::Matchers::ContainsSubstring("Band.value"));
        CHECK_NOTHROW(world.tick());
        CHECK(World::faults().size() == 1);
        world.solo([](game::Unit& unit) { unit.hi = 6; });
        CHECK(world.band().value == 5);
        CHECK(World::faults().size() == 1);
    }
    SECTION("a newcomer gets no trait") {
        world.solo([](game::Unit& unit) { unit.away = true; });
        REQUIRE(world.kept<game::Band>() == nullptr);
        world.solo([&](game::Unit& unit) {
            unit.away = false;
            cross(unit);
        });
        CHECK(world.kept<game::Band>() == nullptr);
        CHECK(world.registry.view<game::Band>().size() == others - 1);
        CHECK(World::faults().size() == 1);
        CHECK_NOTHROW(world.tick());
    }
}

TEST_CASE("clamped keeps: pair, reduced and default-only keeps", "[runtime][rule-keep][clamped]") {
    World world;
    world.solo([](game::Unit& unit) {
        unit.zone = 0;
        unit.n    = 1;
    });
    REQUIRE(world.kept<game::Near>() != nullptr);
    CHECK(world.kept<game::Near>()->slot == 1);
    world.solo([](game::Unit& unit) { unit.n = 6; });
    CHECK(world.kept<game::Near>()->slot == 2);
    REQUIRE(world.kept<game::Star>() != nullptr);
    CHECK(world.kept<game::Star>()->points == 4);

    const auto crowd = [&] { return world.registry.get<game::Crowd>(World::slots().North).n; };
    CHECK(crowd() == 2);
    world.registry.patch<game::Zone>(World::slots().North, [](game::Zone& zone) { zone.cap = 4; });
    world.tick();
    CHECK(crowd() == 4);
    world.registry.patch<game::Zone>(World::slots().North, [](game::Zone& zone) { zone.cap = 9; });
    world.tick();
    CHECK(crowd() == 5);
}

TEST_CASE("clamped keeps: every other maker completes a value before its bounds apply", "[runtime][clamped]") {
    World world;
    const auto fill = [&](entt::entity entity) { return world.registry.get<game::Pot>(entity).fill; };
    const auto glow = [&](entt::entity entity) { return world.registry.get<game::Probe>(entity).glow; };
    CHECK(fill(World::slots().Declared) == 100);
    CHECK_FALSE(world.registry.valid(World::slots().Stray));
    CHECK(fill(World::slots().Small) == 5);
    CHECK(fill(World::slots().Large) == 100);
    // Spawns whose overrides raise the template's cap.
    std::vector<int> raised(100);
    for (const auto [entity, pot] : world.registry.view<game::Pot>().each()) {
        if (pot.cap == 80 || pot.cap == 90) {
            raised.at(pot.cap) = pot.fill;
        }
    }
    CHECK(raised[90] == 60);
    CHECK(raised[80] == 70);
    CHECK(glow(World::slots().Seen) == 3);
    CHECK(glow(World::slots().Unseen) == -1);
}

TEST_CASE("clamped keeps: the seeded driver never stores a value outside its bounds",
          "[runtime][rule-keep][clamped][churn]") {
    World world(true);
    int outside = 0;
    for (int frame = 0; frame < 120; ++frame) {
        world.tick();
        for (const auto [entity, level] : world.registry.view<game::Level>().each()) {
            outside += level.value < 0 || level.value > 4 ? 1 : 0;
        }
        for (const auto [entity, band] : world.registry.view<game::Band>().each()) {
            outside += band.value < band.lo || band.value > band.hi ? 1 : 0;
        }
        for (const auto [entity, crowd] : world.registry.view<game::Crowd>().each()) {
            outside += crowd.n > crowd.cap ? 1 : 0;
        }
    }
    CHECK(outside == 0);
    CHECK(world.log().adds > 50);
    CHECK(world.log().removes > 50);
    CHECK(backend::runtime_fault_count() > 20);
    CHECK_FALSE(world.registry.all_of<game::Span>(World::slots().Crossed));
    CHECK(world.registry.view<game::Span>().size() == 6);
}

// Leaves the scheduler mid-commit, so it runs last.
TEST_CASE("clamped keeps: check mode finds a missed change of the moved value", "[runtime][rule-keep][clamped]") {
    World world;
    world.solo([](game::Unit& unit) { unit.n = 7; });
    // Without the host-write check, the direct writes reach the keep check.
    backend::host_write_check() = nullptr;
    auto& unit = world.registry.get<game::Unit>(World::slots().Solo);
    unit.n     = 2;
    REQUIRE_THROWS_WITH(world.tick(),
                        Catch::Matchers::ContainsSubstring("clamped_keeps.LevelFact") &&
                            Catch::Matchers::ContainsSubstring("stale values"));
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
