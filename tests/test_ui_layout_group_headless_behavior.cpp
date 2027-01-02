#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

namespace {
namespace game = cactus_gen::ui_layout_group_runtime;
namespace ui   = cactus_gen::stdlib::ui;
}  // namespace

TEST_CASE("Rules run before and after the whole Standard UI layout", "[runtime][stdlib][ui][layout]") {
    cactus_raylib_fake::reset();
    cactus_raylib_fake::set_window_ready(true);
    cactus_raylib_fake::set_screen_size(640, 360);
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    const auto item = registry.view<game::Badge>().front();

    cactus_headless_test::drive_frame(registry);
    CHECK(registry.get<game::Badge>(item).width == 10.0F);
    CHECK_FALSE(registry.get<ui::Node>(item).visible);
    CHECK(registry.get<ui::ComputedLayout>(item).effective_visible);
    CHECK(registry.get<ui::ComputedLayout>(item).position.x == 0.0F);

    cactus_headless_test::drive_frame(registry);
    CHECK(registry.get<game::Badge>(item).width == 20.0F);
    CHECK_FALSE(registry.get<ui::ComputedLayout>(item).effective_visible);
    CHECK(registry.get<ui::ComputedLayout>(item).position.x == 20.0F);
}
