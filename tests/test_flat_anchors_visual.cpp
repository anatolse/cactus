// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_VISUAL_GENERATED_CPP
#error "CACTUS_VISUAL_GENERATED_CPP must name the generated translation unit"
#endif
#ifndef CACTUS_VISUAL_TEST_OUTPUT_DIR
#error "CACTUS_VISUAL_TEST_OUTPUT_DIR must name a directory relative to the test's working directory"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_VISUAL_GENERATED_CPP

#include "pixel_inspection.hpp"
#include "visual_frame.hpp"

#include <catch2/catch_test_macros.hpp>
#include <raylib.h>

#include <string>

namespace {

bool near(const Image& image, const int x, const int y, const int r, const int g, const int b) {
    const Color expected{.r = static_cast<unsigned char>(r),
                         .g = static_cast<unsigned char>(g),
                         .b = static_cast<unsigned char>(b),
                         .a = 255};
    return cactus_visual_test::colors_close(GetImageColor(image, x, y), expected, 8);
}

}  // namespace

TEST_CASE("flat anchors visual: sprites and shapes keep their reference points",
          "[example-behavior][flat-renderers][visual]") {
    const auto config = cactus::runtime::entt_backend::generated_project_config();
    InitWindow(config.window_width, config.window_height, config.window_title);
    SetTargetFPS(config.target_fps);

    entt::registry registry;
    cactus::runtime::entt_backend::generated_init_project(registry);
    cactus::runtime::entt_backend::generated_load_project(registry);

    const std::string path = std::string{CACTUS_VISUAL_TEST_OUTPUT_DIR} + "/flat_anchors.png";
    const Image shot       = cactus_visual_test::capture(registry, path, BLACK);
    CloseWindow();
    REQUIRE(shot.data != nullptr);

    // The sprite's top-left corner is its position.
    CHECK(near(shot, 110, 110, 255, 0, 0));
    CHECK(near(shot, 130, 130, 255, 255, 255));
    CHECK(near(shot, 95, 95, 0, 0, 0));
    // A rectangle's origin point is its position.
    CHECK(near(shot, 205, 105, 255, 0, 0));
    CHECK(near(shot, 195, 105, 0, 0, 0));
    CHECK(near(shot, 282, 92, 255, 0, 0));
    CHECK(near(shot, 282, 112, 0, 0, 0));
    // A rectangle turns about its origin point.
    CHECK(near(shot, 395, 120, 255, 0, 0));
    CHECK(near(shot, 405, 105, 0, 0, 0));
    // A circle is centered on its position moved back by origin.
    CHECK(near(shot, 500, 100, 0, 255, 0));
    CHECK(near(shot, 517, 100, 0, 255, 0));
    CHECK(near(shot, 515, 115, 0, 0, 0));
    CHECK(near(shot, 575, 100, 0, 255, 0));
    CHECK(near(shot, 606, 100, 0, 255, 0));
    CHECK(near(shot, 613, 100, 0, 0, 0));

    UnloadImage(shot);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
