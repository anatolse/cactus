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

#include "visual_frame.hpp"

#include <catch2/catch_test_macros.hpp>
#include <raylib.h>

#include <cmath>
#include <string>

namespace {

struct Shot {
    Image image{};

    // The fixture's camera makes world points screen pixels.
    [[nodiscard]] Color at(const float x, const float y) const {
        return GetImageColor(image, static_cast<int>(x), static_cast<int>(y));
    }

    [[nodiscard]] bool drawn(const float x, const float y) const {
        const Color c = at(x, y);
        return c.r + c.g + c.b > 24;
    }

    // A point of a box turned by `angle` about `pivot`.
    [[nodiscard]] bool drawn_turned(const Vector2 pivot, const float angle, const float dx, const float dy) const {
        return drawn(pivot.x + (dx * std::cos(angle)) - (dy * std::sin(angle)),
                     pivot.y + (dx * std::sin(angle)) + (dy * std::cos(angle)));
    }
};

}  // namespace

TEST_CASE("drawn scale visual: shapes and sprites grow by their scale", "[example-behavior][drawn-scale][visual]") {
    const auto config = cactus::runtime::entt_backend::generated_project_config();
    InitWindow(config.window_width, config.window_height, config.window_title);
    SetTargetFPS(config.target_fps);

    entt::registry registry;
    cactus::runtime::entt_backend::generated_init_project(registry);
    cactus::runtime::entt_backend::generated_load_project(registry);

    const std::string path = std::string{CACTUS_VISUAL_TEST_OUTPUT_DIR} + "/drawn_scale.png";
    const Shot shot{.image = cactus_visual_test::capture(registry, path, BLACK)};
    CloseWindow();
    REQUIRE(shot.image.data != nullptr);

    // Wide: 40x20 at scale (2, 3) is 80x60, centered on its pivot and turned by 0.5.
    const Vector2 wide{.x = 100.0F, .y = 100.0F};
    CHECK(shot.drawn_turned(wide, 0.5F, 35.0F, 0.0F));
    CHECK(shot.drawn_turned(wide, 0.5F, 0.0F, 26.0F));
    CHECK_FALSE(shot.drawn_turned(wide, 0.5F, 46.0F, 0.0F));
    CHECK_FALSE(shot.drawn_turned(wide, 0.5F, 0.0F, 34.0F));

    // Plain: scale one, top-left corner at its position.
    CHECK(shot.drawn(316.0F, 116.0F));
    CHECK_FALSE(shot.drawn(296.0F, 116.0F));

    // Round: radius 16 * 1.5 around position - origin * scale = (97, 300).
    CHECK(shot.drawn(118.0F, 300.0F));
    CHECK_FALSE(shot.drawn(123.0F, 300.0F));

    // Oval: radii 32 and 16.
    CHECK(shot.drawn(329.0F, 300.0F));
    CHECK(shot.drawn(300.0F, 313.0F));
    CHECK_FALSE(shot.drawn(335.0F, 300.0F));
    CHECK_FALSE(shot.drawn(300.0F, 319.0F));

    // Tile: 64x32 at scale (0.5, 2) is 32x64.
    CHECK(shot.drawn(516.0F, 160.0F));
    CHECK_FALSE(shot.drawn(536.0F, 132.0F));
    CHECK_FALSE(shot.drawn(516.0F, 168.0F));

    UnloadImage(shot.image);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
