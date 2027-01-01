// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <vector>

namespace {

namespace game  = cactus_gen::forest_bombs;
using Transform = cactus_gen::stdlib::transform::volume::WorldTransform;

template <typename Trait>
std::size_t count(entt::registry& registry) {
    return registry.view<Trait>().size();
}

struct Forest {
    entt::registry registry;
    entt::entity thrower{entt::null};

    Forest() {
        cactus_raylib_fake::reset();
        cactus::runtime::entt_backend::generated_init_project(registry);
        cactus::runtime::entt_backend::generated_load_project(registry);
        cactus_headless_test::dispatch_load_event(registry);
        thrower = cactus_gen::detail::generated_named_slots().forest_bombs.Player1;
    }

    void frame() {
        cactus_headless_test::drive_frame(registry, 1.0F / 60.0F);
    }

    // Has the first player throw, then puts the bomb where the next frame lands it.
    void throw_onto(Vector3 ground) {
        cactus_raylib_fake::set_key_down(KEY_SPACE, true);
        frame();
        cactus_raylib_fake::set_key_down(KEY_SPACE, false);
        REQUIRE(count<game::Bomb>(registry) == 1);
        const auto bomb = *registry.view<game::Bomb>().begin();
        registry.patch<Transform>(bomb, [&](auto& place) { place.position = {ground.x, 0.01F, ground.z}; });
        registry.patch<game::Bomb>(bomb, [](auto& state) { state.velocity = {0.0F, -3.0F, 0.0F}; });
    }

    [[nodiscard]] std::vector<entt::entity> trees_within(Vector3 center, float radius) {
        std::vector<entt::entity> near;
        for (const auto [tree, place] : registry.view<game::TreeRoot, Transform>().each()) {
            if (Vector3Distance(place.position, center) < radius) {
                near.push_back(tree);
            }
        }
        return near;
    }

    [[nodiscard]] int score(entt::entity player) {
        return registry.get<game::Score>(player).trees_hit;
    }
};

}  // namespace

TEST_CASE("Forest bombs: a blast fells the trees in its radius with their crowns", "[forest-bombs][headless]") {
    Forest forest;
    const Vector3 center{-5.0F, 0.0F, 0.5F};
    const auto all  = count<game::TreeRoot>(forest.registry);
    const auto near = forest.trees_within(center, game::BOMB_RADIUS);
    REQUIRE(near.size() >= 2);
    REQUIRE(near.size() < all);

    forest.throw_onto(center);
    forest.frame();

    for (const auto tree : near) {
        CHECK_FALSE(forest.registry.valid(tree));
    }
    CHECK(count<game::TreeRoot>(forest.registry) == all - near.size());
    CHECK(count<game::TreeCrown>(forest.registry) == all - near.size());
    CHECK(count<game::Bomb>(forest.registry) == 0);
}

TEST_CASE("Forest bombs: only the thrower scores, once for each tree", "[forest-bombs][headless]") {
    Forest forest;
    const Vector3 center{-5.0F, 0.0F, 0.5F};
    const auto near  = forest.trees_within(center, game::BOMB_RADIUS);
    const auto other = cactus_gen::detail::generated_named_slots().forest_bombs.Player2;

    forest.throw_onto(center);
    forest.frame();
    forest.frame();

    CHECK(forest.score(forest.thrower) == static_cast<int>(near.size()));
    CHECK(forest.score(other) == 0);
}

TEST_CASE("Forest bombs: a bomb that hits nothing still goes away", "[forest-bombs][headless]") {
    Forest forest;
    const Vector3 center{25.0F, 0.0F, 25.0F};
    const auto all = count<game::TreeRoot>(forest.registry);
    REQUIRE(forest.trees_within(center, game::BOMB_RADIUS).empty());

    forest.throw_onto(center);
    CHECK(count<game::Bomb>(forest.registry) == 1);
    forest.frame();

    CHECK(count<game::Bomb>(forest.registry) == 0);
    CHECK(count<game::TreeRoot>(forest.registry) == all);
    CHECK(forest.score(forest.thrower) == 0);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
