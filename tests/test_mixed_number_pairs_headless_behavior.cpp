// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <utility>

namespace {

namespace game = cactus_gen::mixed_number_pairs_runtime;

struct World {
    entt::registry registry;

    World() {
        cactus_headless_test::init_and_load(registry);
        cactus_headless_test::drive_frame(registry);
    }

    template <typename Trait, typename Field>
    Trait& at(Field Trait::* field, Field value) {
        for (const auto [entity, trait] : registry.view<Trait>().each()) {
            if (trait.*field == value) {
                return trait;
            }
        }
        FAIL("no entity with " << value);
        std::unreachable();
    }
};

TEST_CASE("An int joins every float that where: finds equal", "[headless][equality-join]") {
    World world;
    CHECK(world.at(&game::Item::slot, 16777217).value == 5);
    CHECK(world.at(&game::Item::slot, 3).value == 7);
    CHECK(world.at(&game::Item::slot, 1).value == 0);

    const auto sources = world.registry.view<game::Source>();
    for (const auto source : sources) {
        world.registry.patch<game::Source>(source, [](game::Source& value) { value.value += 10; });
    }
    cactus_headless_test::drive_frame(world.registry);
    CHECK(world.at(&game::Item::slot, 16777217).value == 15);
    CHECK(world.at(&game::Item::slot, 3).value == 17);
    CHECK(world.at(&game::Item::slot, 1).value == 0);
}

TEST_CASE("A grid region holds every cell that where: accepts", "[headless][grid-region]") {
    World world;
    const auto& two = world.at(&game::Near::x, 2);
    const auto& six = world.at(&game::Near::x, 6);
    CHECK(two.small == 1);
    CHECK(six.small == 0);
    CHECK(two.huge == 1);
    CHECK(six.huge == 1);
    CHECK(two.disk == 1);
    CHECK(six.disk == 1);
    CHECK(world.at(&game::Far::x, 16777217).seen == 1);
    CHECK(world.at(&game::Far::x, 16777219).seen == 0);
    CHECK(world.at(&game::Distant::x, 1073741864).seen == 1);
    CHECK(world.at(&game::Distant::x, 1073741899).seen == 0);
}

}  // namespace
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
