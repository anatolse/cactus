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

namespace {

using WorldTransform = cactus_gen::stdlib::transform::flat::WorldTransform;
using Shape          = cactus_gen::stdlib::render::shapes::Shape;

// examples/blue-square/square.cactus: Square starts at (375, 275), 50x50,
// color #6495EDFF, SPEED = 200.0, MoveX bound to A(-)/D(+).
constexpr Vector2 kStartPosition{.x = 375.0F, .y = 275.0F};
constexpr Vector2 kShapeSize{.x = 50.0F, .y = 50.0F};
constexpr Color kShapeColor{.r = 0x64, .g = 0x95, .b = 0xED, .a = 0xFF};
constexpr float kSpeed = 200.0F;
constexpr float kDt    = 0.1F;

Vector2 square_position(const entt::registry& registry) {
    return registry.get<WorldTransform>(cactus_gen::detail::generated_named_slots().square.Square).position;
}

}  // namespace

TEST_CASE("blue-square headless: scripted MoveX input moves the square, which is drawn",
          "[example-behavior][blue-square]") {
    cactus_raylib_fake::reset();
    cactus_raylib_fake::set_key_down(KEY_D, true);

    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kDt);

    const Vector2 expected_position{.x = kStartPosition.x + (kSpeed * kDt), .y = kStartPosition.y};
    CHECK(cactus_raylib_fake::approx_equal(square_position(registry), expected_position));
    const auto& shape = registry.get<Shape>(cactus_gen::detail::generated_named_slots().square.Square);
    CHECK(cactus_raylib_fake::approx_equal(shape.size, kShapeSize));
    CHECK(cactus_raylib_fake::colors_equal(to_raylib_color(shape.color), kShapeColor));
    // square.cactus never sets Shape.origin or WorldTransform.rotation: position is the top-left corner.
    CHECK(cactus_raylib_fake::approx_equal(shape.origin, Vector2{.x = 0.0F, .y = 0.0F}));
    CHECK(registry.get<WorldTransform>(cactus_gen::detail::generated_named_slots().square.Square).rotation ==
          Catch::Approx(0.0F));
    CHECK(cactus_headless_test::drawing_rule_rows("DrawShapes") == 1);
    // No line can exist, so the line renderer never starts.
    CHECK(cactus_headless_test::drawing_rule_rows("DrawLines") == -1);
}

TEST_CASE("blue-square headless: no scripted input leaves the square at its starting position",
          "[example-behavior][blue-square]") {
    // Guards against a test that would pass regardless of whether input is
    // actually wired up: with nothing scripted, the square must not move.
    cactus_raylib_fake::reset();

    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kDt);

    CHECK(cactus_raylib_fake::approx_equal(square_position(registry), kStartPosition));
}

TEST_CASE("blue-square headless: repeated scripted MoveX input across multiple frames accumulates movement",
          "[example-behavior][blue-square]") {
    // Guards against frame-event delivery bugs that only manifest on the
    // second-plus tick (queued/duplicated/dropped events) — blue-square's
    // other two scenarios only ever drive a single frame.
    cactus_raylib_fake::reset();
    cactus_raylib_fake::set_key_down(KEY_D, true);

    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kDt);
    constexpr int kFrameCount = 4;
    for (int frame = 0; frame < kFrameCount; ++frame) {
        if (frame > 0) {
            cactus_headless_test::drive_frame(registry, kDt);
        }
        const Vector2 expected_position{.x = kStartPosition.x + (kSpeed * kDt * static_cast<float>(frame + 1)),
                                        .y = kStartPosition.y};
        CHECK(cactus_raylib_fake::approx_equal(square_position(registry), expected_position));
        CHECK(cactus_headless_test::drawing_rule_rows("DrawShapes") == 1);
    }
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
