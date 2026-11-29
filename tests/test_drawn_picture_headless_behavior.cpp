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

#include <catch2/catch_test_macros.hpp>

#include <cmath>

namespace {

namespace fake = cactus_raylib_fake;

using Picture        = cactus_gen::drawn_picture::Picture;
using WorldTransform = cactus_gen::stdlib::transform::flat::WorldTransform;
using Shape          = cactus_gen::stdlib::render::shapes::Shape;

auto& slots() {
    return cactus_gen::detail::generated_named_slots().drawn_picture;
}

bool near_color(const Color actual, const Color expected) {
    const auto close = [](unsigned char a, unsigned char b) { return std::abs(int{a} - int{b}) <= 1; };
    return close(actual.r, expected.r) && close(actual.g, expected.g) && close(actual.b, expected.b) &&
           close(actual.a, expected.a);
}

struct World {
    entt::registry registry;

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

    void picture_off() {
        for (const auto [entity, picture] : registry.view<Picture>().each()) {
            picture.shown = false;
        }
    }
};

}  // namespace

TEST_CASE("drawn picture: the simulation keeps its truth", "[example-behavior][drawn-picture]") {
    World world;
    const auto& pose = world.registry.get<WorldTransform>(slots().Box);
    CHECK(fake::approx_equal(pose.position, Vector2{.x = 100.0F, .y = 100.0F}));
    CHECK(pose.rotation == 0.0F);
    CHECK(fake::colors_equal(to_raylib_color(world.registry.get<Shape>(slots().Box).color),
                             Color{.r = 128, .g = 128, .b = 128, .a = 255}));
}

TEST_CASE("drawn picture: shapes and sprites are drawn with or without a projection",
          "[example-behavior][drawn-picture]") {
    World world;
    CHECK(cactus_headless_test::drawing_rule_rows("DrawShapes") == 4);
    CHECK(cactus_headless_test::drawing_rule_rows("DrawSprites") == 1);
    world.picture_off();
    world.frame();
    CHECK(cactus_headless_test::drawing_rule_rows("DrawShapes") == 4);
    CHECK(cactus_headless_test::drawing_rule_rows("DrawSprites") == 1);
}

TEST_CASE("drawn picture: text takes its entity's drawn pose and color", "[example-behavior][drawn-picture]") {
    World world;
    CHECK(fake::find_call<fake::RecordedDrawTextPro>(fake::call_log(), [](const auto& call) {
              return fake::approx_equal(call.position, Vector2{.x = 20.0F, .y = -192.0F}) &&
                     near_color(call.tint, Color{.r = 255, .g = 255, .b = 255, .a = 128});
          }) != nullptr);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
