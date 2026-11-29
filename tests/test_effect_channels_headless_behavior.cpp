// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "fake_raylib/drawn_picture_probe.hpp"
#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/fake_raylib_assertions.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

namespace {

namespace fake = cactus_raylib_fake;

using WorldTransform = cactus_gen::stdlib::transform::flat::WorldTransform;
using Shape        = cactus_gen::stdlib::render::shapes::Shape;
using SeenRing       = cactus_gen::effect_channels::SeenRing;
using DrawnPose      = cactus_gen::stdlib::transform::flat::DrawnPose;
using DrawnColor     = cactus_gen::stdlib::render::picture::DrawnColor;

auto& slots() {
    return cactus_gen::detail::generated_named_slots().effect_channels;
}

bool near_color(const Color actual, const Color expected) {
    const auto close = [](unsigned char a, unsigned char b) { return std::abs(int{a} - int{b}) <= 1; };
    return close(actual.r, expected.r) && close(actual.g, expected.g) && close(actual.b, expected.b) &&
           close(actual.a, expected.a);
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
        fake::clear_call_log();
        cactus_headless_test::drive_frame(registry);
    }

    [[nodiscard]] DrawnPose pose(entt::entity entity) const {
        return probe.pose(entity).value();
    }

    [[nodiscard]] DrawnColor paint(entt::entity entity) const {
        return probe.paint(entity).value();
    }
};

}  // namespace

TEST_CASE("effect channels: shifts of one target sum", "[example-behavior][effect-channels]") {
    World world;
    CHECK(fake::approx_equal(world.pose(slots().Shifted).position, Vector2{.x = 103.0F, .y = 102.0F}));
}

TEST_CASE("effect channels: scales of one target multiply per axis", "[example-behavior][effect-channels]") {
    World world;
    const auto scaled = world.pose(slots().Scaled);
    CHECK(std::abs(scaled.scale.x - 1.08F) < 0.0001F);
    CHECK(std::abs(scaled.scale.y - 1.08F) < 0.0001F);
}

TEST_CASE("effect channels: turns of one target sum", "[example-behavior][effect-channels]") {
    World world;
    CHECK(std::abs(world.pose(slots().Turned).rotation - 0.75F) < 0.0001F);
}

TEST_CASE("effect channels: tints of one target multiply", "[example-behavior][effect-channels]") {
    World world;
    CHECK(near_color(to_raylib_color(world.paint(slots().Tinted).tint),
                     Color{.r = 255, .g = 255, .b = 128, .a = 128}));
}

TEST_CASE("effect channels: glows of one target add past white", "[example-behavior][effect-channels]") {
    World world;
    const auto glow = world.paint(slots().Glowing).glow;
    CHECK(std::abs(glow.r - ((128.0F + 160.0F) / 255.0F)) < 0.0001F);
    CHECK(glow.a == 0.0F);
}

TEST_CASE("effect channels: a channel eases from start to end", "[example-behavior][effect-channels]") {
    World world;
    CHECK(fake::approx_equal(world.pose(slots().Eased).position, Vector2{.x = 301.0F, .y = 200.0F}));
}

TEST_CASE("effect channels: a target with no effect is drawn as authored", "[example-behavior][effect-channels]") {
    World world;
    const auto pose  = world.pose(slots().Plain);
    const auto paint = world.paint(slots().Plain);
    CHECK(fake::approx_equal(pose.position, Vector2{.x = 400.0F, .y = 200.0F}));
    CHECK(fake::approx_equal(pose.scale, Vector2{.x = 1.0F, .y = 1.0F}));
    CHECK(fake::colors_equal(to_raylib_color(paint.tint), Color{.r = 255, .g = 255, .b = 255, .a = 255}));
    CHECK(fake::colors_equal(to_raylib_color(paint.glow), Color{.r = 0, .g = 0, .b = 0, .a = 0}));
}

TEST_CASE("effect channels: the simulation keeps its truth", "[example-behavior][effect-channels]") {
    World world;
    world.frame();
    const auto& pose = world.registry.get<WorldTransform>(slots().Shifted);
    CHECK(fake::approx_equal(pose.position, Vector2{.x = 100.0F, .y = 100.0F}));
    CHECK(fake::colors_equal(to_raylib_color(world.registry.get<Shape>(slots().Tinted).color),
                             Color{.r = 128, .g = 128, .b = 128, .a = 255}));
    CHECK(world.registry.get<WorldTransform>(slots().Scaled).scale.x == 1.0F);
}

TEST_CASE("effect channels: a game channel folds like the stdlib ones", "[example-behavior][effect-channels]") {
    World world;
    CHECK(world.registry.get<SeenRing>(slots().Marked).width == 5.0F);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
