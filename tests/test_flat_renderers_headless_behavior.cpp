// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "fake_raylib/drawing_rule_draws.hpp"
#include "fake_raylib/drawn_picture_probe.hpp"
#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/fake_raylib_assertions.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {

namespace fake = cactus_raylib_fake;

using cactus_headless_test::drawing_rule_rows;

using WorldTransform = cactus_gen::stdlib::transform::flat::WorldTransform;
using DrawnPose      = cactus_gen::stdlib::transform::flat::DrawnPose;
using DrawnColor     = cactus_gen::stdlib::render::picture::DrawnColor;
using Renderer       = cactus_gen::stdlib::render::sprites::Renderer;

constexpr int kFramesPerSecond = 60;

auto& slots() {
    return cactus_gen::detail::generated_named_slots().flat_renderers;
}

struct World {
    entt::registry registry;
    cactus_headless_test::DrawnPictureProbe<DrawnPose, DrawnColor> probe{registry};

    World() {
        fake::reset();
        fake::set_window_ready(true);
        cactus_headless_test::init_and_load(registry);
        frame();
    }

    void frame() {
        cactus_headless_test::drive_frame(registry);
    }
};

}  // namespace

#ifdef CACTUS_NO_PROJECTION_FUSION
TEST_CASE("flat renderers: with no effect the picture is the simulation's", "[example-behavior][flat-renderers]") {
    World world;
    for (const auto [entity, xf] : world.registry.view<WorldTransform>().each()) {
        const auto pose  = world.probe.pose(entity);
        const auto paint = world.probe.paint(entity);
        REQUIRE(pose.has_value());
        REQUIRE(paint.has_value());
        if (world.registry.all_of<cactus_gen::flat_renderers::Picture>(entity)) {
            continue;
        }
        CHECK(fake::approx_equal(pose->position, xf.position));
        CHECK(pose->rotation == xf.rotation);
        CHECK(fake::approx_equal(pose->scale, xf.scale));
        CHECK(fake::colors_equal(to_raylib_color(paint->tint), Color{.r = 255, .g = 255, .b = 255, .a = 255}));
        CHECK(fake::colors_equal(to_raylib_color(paint->glow), Color{.r = 0, .g = 0, .b = 0, .a = 0}));
    }
}
#else
TEST_CASE("flat renderers: with no effect the picture is not stored", "[example-behavior][flat-renderers]") {
    World world;
    for (const auto entity : world.registry.view<WorldTransform>()) {
        const bool changed = world.registry.all_of<cactus_gen::flat_renderers::Picture>(entity);
        CHECK(world.probe.pose(entity).has_value() == changed);
        CHECK(world.probe.paint(entity).has_value() == changed);
    }
}
#endif

TEST_CASE("flat renderers: a picture change moves and recolors the drawn picture only",
          "[example-behavior][flat-renderers]") {
    World world;
    const auto pose  = world.probe.pose(slots().Painted);
    const auto paint = world.probe.paint(slots().Painted);
    REQUIRE(pose.has_value());
    REQUIRE(paint.has_value());
    CHECK(fake::approx_equal(pose->position, Vector2{.x = 280.0F, .y = -250.0F}));
    CHECK(fake::colors_equal(to_raylib_color(paint->tint), Color{.r = 255, .g = 0, .b = 0, .a = 255}));
    CHECK(fake::approx_equal(world.registry.get<WorldTransform>(slots().Painted).position,
                             Vector2{.x = 260.0F, .y = -250.0F}));
}

TEST_CASE("flat renderers: one rule per renderer draws plain and changed rows alike",
          "[example-behavior][flat-renderers]") {
    World world;
    world.frame();
    // Each rule needs a DrawnPose and a DrawnColor: twelve visible sprites, two with a picture change, all drawn.
    CHECK(drawing_rule_rows("DrawSprites") == 12);
    CHECK(drawing_rule_rows("DrawShapes") == 9);
    CHECK(drawing_rule_rows("DrawLines") == 3);
    CHECK(drawing_rule_rows("DrawNegatives") == 1);
}

TEST_CASE("flat renderers: an animation advances the frame by fps and wraps", "[example-behavior][flat-renderers]") {
    World world;
    const int start = world.registry.get<Renderer>(slots().Spinner).frame;
    for (int i = 0; i < kFramesPerSecond; ++i) {
        world.frame();
    }
    // Ten frames in one second from `start`, wrapped by four.
    CHECK(world.registry.get<Renderer>(slots().Spinner).frame == (start + 10) % 4);
}

TEST_CASE("flat renderers: a paused animation keeps its frame", "[example-behavior][flat-renderers]") {
    World world;
    for (int i = 0; i < kFramesPerSecond; ++i) {
        world.frame();
    }
    CHECK(world.registry.get<Renderer>(slots().Paused).frame == 1);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
