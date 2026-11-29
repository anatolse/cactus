// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "fake_raylib/drawing_rule_draws.hpp"
#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/fake_raylib_assertions.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace {

void drive_frame(entt::registry& registry) {
    cactus::runtime::entt_backend::generated_inject_external_event(
        cactus_gen::stdlib::core::frameEvent{.dt = 1.0F / 60.0F});
    cactus::runtime::entt_backend::generated_drain_external_events(registry);
}

}  // namespace

TEST_CASE("refactor-bouncy-bubbles-colliders: every wall, including the tilted one, keeps bubbles contained",
          "[runtime][codegen-entt][example][bouncy-bubbles]") {
    // The arena is x:[150,650] y:[50,550] with 20-unit-thick walls (see
    // main.cactus's "Entities: arena walls" comment); RightWall's collider is
    // additionally tilted 3 degrees off its cardinal 90-degree orientation.
    // A generous containment margin absorbs the corner-gap/discrete-tunneling
    // slack the design doc calls out (~14 world units at the tilted corner)
    // without being so loose it would miss a genuine escape.
    constexpr float kMinX     = 150.0F - 40.0F;
    constexpr float kMaxX     = 650.0F + 40.0F;
    constexpr float kMinY     = 50.0F - 40.0F;
    constexpr float kMaxY     = 550.0F + 40.0F;
    constexpr int kFrameCount = 900;  // 15 simulated seconds at 60 fps

    entt::registry registry;
    cactus::runtime::entt_backend::generated_init_project(registry);
    cactus::runtime::entt_backend::generated_load_project(registry);

    const auto wall_view   = registry.view<cactus_gen::main::Wall,
                                           cactus_gen::main::SquareCollider,
                                           cactus_gen::stdlib::transform::flat::WorldTransform>();
    std::size_t wall_count = 0;
    bool saw_tilted_wall   = false;
    for (auto entity : wall_view) {
        ++wall_count;
        const float rotation = registry.get<cactus_gen::stdlib::transform::flat::WorldTransform>(entity).rotation;
        const float mod90    = std::fmod(std::fmod(rotation, std::numbers::pi_v<float> / 2.0F) +
                                           (std::numbers::pi_v<float> / 2.0F),
                                       std::numbers::pi_v<float> / 2.0F);
        if (mod90 > 0.01F && mod90 < (std::numbers::pi_v<float> / 2.0F) - 0.01F) {
            saw_tilted_wall = true;
        }
    }
    REQUIRE(wall_count == 4);
    CHECK(saw_tilted_wall);

    const auto bubble_view   = registry.view<cactus_gen::main::Bubble,
                                             cactus_gen::main::CircleCollider,
                                             cactus_gen::stdlib::transform::flat::WorldTransform>();
    std::size_t bubble_count = 0;
    for (auto entity : bubble_view) {
        (void)entity;
        ++bubble_count;
    }
    REQUIRE(bubble_count == 6);

    for (int frame = 0; frame < kFrameCount; ++frame) {
        drive_frame(registry);
        for (auto entity : bubble_view) {
            const auto& position = registry.get<cactus_gen::stdlib::transform::flat::WorldTransform>(entity).position;
            INFO("frame " << frame << " entity " << static_cast<std::uint32_t>(entity) << " position ("
                           << position.x << ", " << position.y << ")");
            CHECK(position.x >= kMinX);
            CHECK(position.x <= kMaxX);
            CHECK(position.y >= kMinY);
            CHECK(position.y <= kMaxY);
        }
    }
}

TEST_CASE("refactor-bouncy-bubbles-colliders: wall Shape.origin pivots rendering at the collider's own center",
          "[runtime][codegen-entt][example][bouncy-bubbles][render]") {
    // WallTemplate sets shapes.Shape.origin = (270, 10) = size/2, so DrawShapes
    // turns every 540x20 wall about its own WorldTransform.position — matching
    // what SquareCollider already assumes — instead of its top-left corner.
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, 1.0F / 60.0F);

    using WorldTransform = cactus_gen::stdlib::transform::flat::WorldTransform;
    using Shape          = cactus_gen::stdlib::render::shapes::Shape;
    struct ExpectedWall {
        Vector2 position;
        float rotation;
    };
    const std::array<ExpectedWall, 4> expected_walls{{
        {.position = {.x = 400.0F, .y = 40.0F}, .rotation = 0.0F},
        {.position = {.x = 400.0F, .y = 560.0F}, .rotation = 3.14159265F},
        {.position = {.x = 140.0F, .y = 300.0F}, .rotation = 4.71238898F},
        {.position = {.x = 660.0F, .y = 300.0F}, .rotation = 1.62315620F},
    }};

    for (const auto& wall : expected_walls) {
        const Shape* match       = nullptr;
        const WorldTransform* xf = nullptr;
        for (const auto [entity, pose, shape] : registry.view<WorldTransform, Shape>().each()) {
            if (cactus_raylib_fake::approx_equal(pose.position, wall.position) && shape.size.x > 100.0F) {
                match = &shape;
                xf    = &pose;
            }
        }
        INFO("wall at (" << wall.position.x << ", " << wall.position.y << ")");
        REQUIRE(match != nullptr);
        CHECK(match->size.x == Catch::Approx(540.0F));
        CHECK(match->size.y == Catch::Approx(20.0F));
        CHECK(cactus_raylib_fake::approx_equal(match->origin, Vector2{.x = 270.0F, .y = 10.0F}));
        CHECK(xf->rotation == Catch::Approx(wall.rotation).margin(0.0001));
    }
    CHECK(cactus_headless_test::drawing_rule_rows("DrawShapes") ==
          static_cast<int>(registry.view<WorldTransform, Shape>().size_hint()));
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
