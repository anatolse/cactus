#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {
template <typename Trait>
Trait only(entt::registry& registry) {
    return registry.get<Trait>(registry.view<Trait>().front());
}
}  // namespace

TEST_CASE("Two modules may name an action alike and each reads its own key", "[input]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);

    cactus_raylib_fake::set_key_pressed_this_frame(KEY_F, true);
    cactus_headless_test::drive_frame(registry);
    CHECK(only<cactus_gen::main::Seen>(registry).own == 0);
    CHECK(only<cactus_gen::main::Seen>(registry).other == 1);
    CHECK(only<cactus_gen::pad::Hits>(registry).count == 1);

    cactus_raylib_fake::set_key_pressed_this_frame(KEY_F, false);
    cactus_raylib_fake::set_key_pressed_this_frame(KEY_G, true);
    cactus_headless_test::drive_frame(registry);
    CHECK(only<cactus_gen::main::Seen>(registry).own == 1);
    CHECK(only<cactus_gen::main::Seen>(registry).other == 1);
    CHECK(only<cactus_gen::pad::Hits>(registry).count == 1);
}

TEST_CASE("An axis of another module and the mouse step are read with their types", "[input]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    cactus_raylib_fake::set_key_down(KEY_RIGHT, true);
    cactus_raylib_fake::set_mouse_delta({.x = 4.0F, .y = -2.0F});
    cactus_headless_test::drive_frame(registry);
    const auto seen = only<cactus_gen::main::Seen>(registry);
    CHECK(seen.steer == 1.0F);
    CHECK(seen.step.x == 2.0F);
    CHECK(seen.step.y == -1.0F);
}

TEST_CASE("A tool on early_input reads a control first and hides it for that frame", "[input][phases]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    cactus_raylib_fake::set_key_pressed_this_frame(KEY_M, true);
    cactus_headless_test::drive_frame(registry);
    CHECK(only<cactus_gen::main::Presses>(registry).tool == 1);
    CHECK(only<cactus_gen::main::Presses>(registry).game == 1);

    cactus_headless_test::drive_frame(registry);
    CHECK(only<cactus_gen::main::Presses>(registry).tool == 2);
    CHECK(only<cactus_gen::main::Presses>(registry).game == 1);

    cactus_headless_test::drive_frame(registry);
    CHECK(only<cactus_gen::main::Presses>(registry).tool == 3);
}
