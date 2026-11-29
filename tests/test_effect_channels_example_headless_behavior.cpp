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
#include <initializer_list>

namespace {

namespace fake = cactus_raylib_fake;

using WorldTransform = cactus_gen::stdlib::transform::flat::WorldTransform;
using Shape          = cactus_gen::stdlib::render::shapes::Shape;
using Effect         = cactus_gen::stdlib::render::effects::Effect;
using Shake          = cactus_gen::by_hand::Shake;
using DrawnPose      = cactus_gen::stdlib::transform::flat::DrawnPose;
using DrawnColor     = cactus_gen::stdlib::render::picture::DrawnColor;

constexpr int kFramesPastEveryEffect = 70;

auto& slots() {
    return cactus_gen::detail::generated_named_slots().main;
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

    void frames(int count) {
        for (int index = 0; index < count; ++index) {
            frame();
        }
    }

    void press(std::initializer_list<int> keys) {
        for (const int key : keys) {
            fake::set_key_down(key, true);
            fake::set_key_pressed_this_frame(key, true);
        }
        frame();
        for (const int key : keys) {
            fake::set_key_pressed_this_frame(key, false);
            fake::set_key_down(key, false);
        }
    }

    [[nodiscard]] std::size_t effects() const {
        return registry.view<Effect>().size();
    }

    [[nodiscard]] DrawnPose pose(entt::entity entity) const {
        return probe.pose(entity).value();
    }

    // The box's color as the renderer draws it: own color * tint + glow.
    [[nodiscard]] Color drawn_color(entt::entity entity) const {
        const auto paint = probe.paint(entity).value();
        const auto own   = registry.get<Shape>(entity).color;
        return to_raylib_color(CactusColor{.r = (own.r * paint.tint.r) + paint.glow.r,
                                           .g = (own.g * paint.tint.g) + paint.glow.g,
                                           .b = (own.b * paint.tint.b) + paint.glow.b,
                                           .a = (own.a * paint.tint.a) + paint.glow.a});
    }

    [[nodiscard]] float drawn_width(entt::entity entity) const {
        return registry.get<Shape>(entity).size.x * pose(entity).scale.x;
    }
};

const Vector2 kHero{.x = -200.0F, .y = -100.0F};
const Vector2 kLeft{.x = -100.0F, .y = 100.0F};
const Vector2 kRight{.x = 100.0F, .y = 100.0F};

}  // namespace

TEST_CASE("effect channels example: a jolt and a flash together shift and brighten one box",
          "[example-behavior][effect-channels]") {
    World world;
    world.press({KEY_J, KEY_F});
    const auto hero = world.pose(slots().Hero);
    CHECK(hero.position.x > kHero.x);
    CHECK(hero.position.y == kHero.y);
    CHECK(world.drawn_color(slots().Hero).r > 64);
    CHECK(fake::approx_equal(world.registry.get<WorldTransform>(slots().Hero).position, kHero));
    CHECK(fake::colors_equal(to_raylib_color(world.registry.get<Shape>(slots().Hero).color),
                             Color{.r = 64, .g = 128, .b = 255, .a = 255}));
}

TEST_CASE("effect channels example: a jolt eases back to the box's place", "[example-behavior][effect-channels]") {
    World world;
    world.press({KEY_J});
    float last = world.pose(slots().Hero).position.x - kHero.x;
    CHECK(last > 0.0F);
    for (int step = 0; step < 6; ++step) {
        world.frame();
        const float offset = world.pose(slots().Hero).position.x - kHero.x;
        CHECK(offset < last);
        last = offset;
    }
}

TEST_CASE("effect channels example: timed effects end by themselves", "[example-behavior][effect-channels]") {
    World world;
    const auto lasting = world.effects();
    world.press({KEY_J, KEY_F, KEY_P, KEY_O});
    CHECK(world.effects() == lasting + 4);
    world.frames(kFramesPastEveryEffect);
    CHECK(world.effects() == lasting);
    CHECK(fake::approx_equal(world.pose(slots().Hero).position, kHero));
    CHECK(world.drawn_width(slots().Hero) == 60.0F);
    CHECK(fake::colors_equal(world.drawn_color(slots().Hero), Color{.r = 64, .g = 128, .b = 255, .a = 255}));
    CHECK(world.drawn_color(slots().Ghost).a == 255);
}

TEST_CASE("effect channels example: a pop-in starts small", "[example-behavior][effect-channels]") {
    World world;
    world.press({KEY_P});
    CHECK(world.drawn_width(slots().Hero) < 60.0F);
}

TEST_CASE("effect channels example: a fade-out dims the box", "[example-behavior][effect-channels]") {
    World world;
    world.press({KEY_O});
    world.frames(30);
    CHECK(world.drawn_color(slots().Ghost).a < 160);
}

TEST_CASE("effect channels example: the highlight is permanent", "[example-behavior][effect-channels]") {
    World world;
    world.frames(kFramesPastEveryEffect);
    const Color lamp = world.drawn_color(slots().Lamp);
    CHECK(lamp.r > lamp.b);
    CHECK(fake::colors_equal(to_raylib_color(world.registry.get<Shape>(slots().Lamp).color),
                             Color{.r = 128, .g = 128, .b = 128, .a = 255}));
}

TEST_CASE("effect channels example: the hand-made jolt draws the same pose as the stdlib jolt",
          "[example-behavior][effect-channels]") {
    World world;
    world.press({KEY_T});
    REQUIRE(world.registry.view<Shake>().size() == 1);
    bool moved = false;
    for (int step = 0; step < 16; ++step) {
        const auto left  = world.pose(slots().Left).position;
        const auto right = world.pose(slots().Right).position;
        CHECK(left.x - kLeft.x == right.x - kRight.x);
        CHECK(left.y == right.y);
        moved = moved || left.x != kLeft.x;
        world.frame();
    }
    CHECK(moved);
    CHECK(world.registry.view<Shake>().empty());
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
