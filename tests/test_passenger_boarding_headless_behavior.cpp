#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "fake_raylib/drawing_rule_draws.hpp"
#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_CASE("A departing taxi releases its seat and a late arrival cannot complete the next boarding attempt",
          "[example-behavior][passenger-boarding]") {
    using cactus_gen::boarding::Seat;
    using cactus_gen::boarding::Trip;
    using cactus_gen::stdlib::transform::flat::WorldTransform;
    cactus_raylib_fake::reset();
    entt::registry world;
    cactus_headless_test::init_and_load(world);
    const auto& slots = cactus_gen::detail::generated_named_slots().boarding;
    const auto car = slots.Taxi;
    const auto passenger = slots.Passenger;
    const auto frame = [&] { cactus_headless_test::drive_frame(world); };
    const auto door = [&] {
        cactus_raylib_fake::set_key_pressed_this_frame(KEY_SPACE, true);
        frame();
        cactus_raylib_fake::set_key_pressed_this_frame(KEY_SPACE, false);
    };
    const auto wait_frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            frame();
        }
    };

    REQUIRE(world.all_of<Seat::Free>(car));
    const auto curb = world.get<WorldTransform>(passenger).position;
    door();
    REQUIRE(world.all_of<Seat::Reserved>(car));
    CHECK(cactus_headless_test::drawing_rule_rows("DrawShapes") == 3);
    const auto first_ticket = world.get<Seat::Reserved>(car).ticket;
    wait_frames(25);
    CHECK(world.get<WorldTransform>(passenger).position.y < curb.y);
    door();
    CHECK(world.get<Seat::Reserved>(car).ticket == first_ticket);

    cactus_raylib_fake::set_key_down(KEY_D, true);
    frame();
    cactus_raylib_fake::set_key_down(KEY_D, false);
    REQUIRE(world.all_of<Seat::Free>(car));
    CHECK(world.get<Trip>(car).cancelled == 1);
    CHECK(world.get<WorldTransform>(passenger).position.y == curb.y);

    door();
    REQUIRE(world.all_of<Seat::Reserved>(car));
    const auto second_ticket = world.get<Seat::Reserved>(car).ticket;
    REQUIRE(first_ticket != second_ticket);
    wait_frames(70);
    REQUIRE_FALSE(world.valid(first_ticket));
    REQUIRE(world.all_of<Seat::Reserved>(car));
    CHECK(world.get<Seat::Reserved>(car).ticket == second_ticket);
    CHECK(world.get<Trip>(car).boarded == 0);
    wait_frames(30);
    REQUIRE(world.all_of<Seat::Occupied>(car));
    CHECK_FALSE(world.valid(second_ticket));
    CHECK(world.get<Trip>(car).boarded == 1);

    const float x = world.get<WorldTransform>(passenger).position.x;
    cactus_raylib_fake::set_key_down(KEY_D, true);
    wait_frames(20);
    cactus_raylib_fake::set_key_down(KEY_D, false);
    CHECK(world.get<WorldTransform>(passenger).position.x > x);
    CHECK(world.get<WorldTransform>(passenger).position.x ==
          Catch::Approx(world.get<WorldTransform>(car).position.x + 50.0F));
    door();
    REQUIRE(world.all_of<Seat::Occupied>(car));
    cactus_raylib_fake::set_key_down(KEY_A, true);
    wait_frames(20);
    cactus_raylib_fake::set_key_down(KEY_A, false);
    door();
    REQUIRE(world.all_of<Seat::Free>(car));
    CHECK(world.get<WorldTransform>(passenger).position.y == curb.y);
    CHECK(world.get<Trip>(car).boarded == 1);
    CHECK(world.get<Trip>(car).cancelled == 1);
}
