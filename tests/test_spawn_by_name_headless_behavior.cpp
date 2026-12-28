// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {

namespace backend = cactus::runtime::entt_backend;
namespace game    = cactus_gen::spawn_by_name;
namespace flat    = cactus_gen::stdlib::transform::flat;
namespace volume  = cactus_gen::stdlib::transform::volume;

struct Shop {
    entt::registry registry;

    Shop() {
        cactus_raylib_fake::reset();
        cactus_headless_test::init_and_load(registry);
    }

    game::Order& order() { return registry.get<game::Order>(registry.view<game::Order>().front()); }

    // Every entity made by name so far.
    std::vector<entt::entity> spawn(const std::string& name) {
        order().name = name;
        cactus_headless_test::drive_frame(registry);
        const auto view = registry.view<game::Made>();
        return {view.begin(), view.end()};
    }
};

}  // namespace

TEST_CASE("Every public template of the game is listed in order", "[editor][templates]") {
    const auto names = backend::template_names();
    REQUIRE(names.size() == 24);
    CHECK(names[0] == "Flat");
    CHECK(names[3] == "Solo");
    CHECK(names[4] == "Kind01");
    CHECK(names[23] == "Kind20");
}

TEST_CASE("A spawn by name puts each kind of transform at its own position", "[editor][templates]") {
    Shop shop;
    const auto flat_made = shop.spawn("Flat");
    REQUIRE(flat_made.size() == 1);
    CHECK(shop.registry.get<flat::LocalTransform>(flat_made.front()).position.x == 1.0F);
    CHECK(shop.registry.get<flat::WorldTransform>(flat_made.front()).position.y == 2.0F);

    shop.spawn("Deep");
    const auto deep = shop.registry.view<volume::LocalTransform>().front();
    CHECK(shop.registry.all_of<game::Made>(deep));
    CHECK(shop.registry.get<volume::LocalTransform>(deep).position.x == 3.0F);
    CHECK(shop.registry.get<volume::WorldTransform>(deep).position.z == 5.0F);
}

TEST_CASE("A spawn by name happens at the commit and its handle takes commands", "[editor][templates]") {
    Shop shop;
    const auto made = shop.spawn("Bare");
    CHECK_FALSE(shop.order().alive_at_once);
    REQUIRE(made.size() == 1);
    CHECK(shop.registry.get<game::Label>(made.front()).id == 7);
}

TEST_CASE("The last of many templates can be spawned by name", "[editor][templates]") {
    Shop shop;
    const auto made = shop.spawn("Kind20");
    REQUIRE(made.size() == 1);
    CHECK(shop.registry.get<game::Label>(made.front()).id == 120);
}

TEST_CASE("An unknown or private name creates nothing", "[editor][templates]") {
    Shop shop;
    CHECK(shop.spawn("Nothing").empty());
    CHECK(shop.spawn("Private").empty());
    CHECK(shop.registry.view<game::Label>().size() == 0);
}

TEST_CASE("A spawn by name respects a single trait", "[editor][templates]") {
    Shop shop;
    shop.spawn("Solo");
    shop.spawn("Solo");
    CHECK(shop.registry.view<game::Only>().size() == 1);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
