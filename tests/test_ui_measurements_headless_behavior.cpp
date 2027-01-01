#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace game = cactus_gen::ui_measurements_runtime;

TEST_CASE("a rule that only reads the window size sees it change", "[headless][ui]") {
    cactus_raylib_fake::set_window_ready(true);
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    const auto screen = cactus_gen::detail::generated_named_slots().ui_measurements_runtime.Screen;
    cactus_headless_test::drive_frame(registry);
    const auto width = static_cast<float>(cactus::runtime::raylib::GetScreenWidth());
    CHECK(registry.get<game::Board>(screen).size.x == width);
    CHECK(registry.get<game::Label>(screen).width == 20.0F);

    cactus_raylib_fake::set_screen_size(static_cast<int>(width) + 200, 300);
    cactus_headless_test::drive_frame(registry);
    CHECK(registry.get<game::Board>(screen).size.x == width + 200.0F);
    CHECK(registry.get<game::Board>(screen).size.y == 300.0F);
    CHECK(registry.get<game::Label>(screen).width == 20.0F);
}
