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

struct Shot {
    Image image{};

    // The flat camera centers world (0, 0) on the screen.
    [[nodiscard]] bool at(const float x, const float y, const int r, const int g, const int b) const {
        const Color actual =
            GetImageColor(image, static_cast<int>(x) + (image.width / 2), static_cast<int>(y) + (image.height / 2));
        const Color expected{.r = static_cast<unsigned char>(r),
                             .g = static_cast<unsigned char>(g),
                             .b = static_cast<unsigned char>(b),
                             .a = 255};
        return cactus_visual_test::colors_close(actual, expected, 8);
    }

    [[nodiscard]] bool black(const float x, const float y) const {
        return at(x, y, 0, 0, 0);
    }
};

Shot capture() {
    const auto config = cactus::runtime::entt_backend::generated_project_config();
    InitWindow(config.window_width, config.window_height, config.window_title);
    SetTargetFPS(config.target_fps);

    entt::registry registry;
    cactus::runtime::entt_backend::generated_init_project(registry);
    cactus::runtime::entt_backend::generated_load_project(registry);

    const std::string path = std::string{CACTUS_VISUAL_TEST_OUTPUT_DIR} + "/flat_renderers.png";
    Shot shot{.image = cactus_visual_test::capture(registry, path, BLACK)};
    CloseWindow();
    return shot;
}

}  // namespace

TEST_CASE("flat renderers visual: sprites, shapes and lines", "[example-behavior][flat-renderers][visual]") {
    // One window for every section.
    static const Shot shot = capture();
    REQUIRE(shot.image.data != nullptr);

    SECTION("a sprite's top-left corner is its position") {
        CHECK(shot.at(-370.0F, -240.0F, 255, 0, 0));
        CHECK(shot.at(-350.0F, -220.0F, 255, 255, 255));
        CHECK(shot.black(-385.0F, -245.0F));
    }
    SECTION("flips mirror the image") {
        CHECK(shot.at(-310.0F, -240.0F, 0, 255, 0));
        CHECK(shot.at(-250.0F, -240.0F, 0, 0, 255));
    }
    SECTION("a quarter turn turns the sprite about its corner") {
        CHECK(shot.at(-170.0F, -240.0F, 255, 0, 0));
        CHECK(shot.at(-170.0F, -220.0F, 0, 255, 0));
        CHECK(shot.black(-150.0F, -240.0F));
    }
    SECTION("scale multiplies the size") {
        CHECK(shot.at(-120.0F, -230.0F, 255, 0, 0));
        CHECK(shot.at(-80.0F, -190.0F, 255, 255, 255));
    }
    SECTION("frames are columns of the texture and wrap") {
        CHECK(shot.at(10.0F, -240.0F, 0, 255, 0));
        CHECK(shot.at(30.0F, -240.0F, 0, 255, 0));
        CHECK(shot.at(10.0F, -220.0F, 255, 255, 255));
        CHECK(shot.at(70.0F, -240.0F, 255, 0, 0));
        CHECK(shot.at(70.0F, -220.0F, 0, 0, 255));
    }
    SECTION("a hidden sprite is not drawn") {
        CHECK(shot.black(140.0F, -230.0F));
    }
    SECTION("a higher layer is drawn over a later sprite") {
        CHECK(shot.at(195.0F, -245.0F, 255, 255, 0));
    }
    SECTION("a sprite follows its drawn pose and color") {
        CHECK(shot.black(265.0F, -235.0F));
        CHECK(shot.at(285.0F, -235.0F, 255, 0, 0));
    }
    SECTION("a game rule copied from DrawSprites draws its own fragments") {
        CHECK(shot.at(350.0F, -240.0F, 0, 255, 255));
        CHECK(shot.at(370.0F, -220.0F, 0, 0, 0));
        CHECK(shot.at(350.0F, -220.0F, 255, 255, 0));
    }

    SECTION("a rectangle's origin point is its position, and it turns about it") {
        CHECK(shot.at(-375.0F, -95.0F, 255, 0, 0));
        CHECK(shot.black(-385.0F, -95.0F));
        CHECK(shot.at(-298.0F, -108.0F, 255, 0, 0));
        CHECK(shot.black(-298.0F, -88.0F));
        CHECK(shot.at(-180.0F, -115.0F, 255, 0, 0));
        CHECK(shot.black(-195.0F, -100.0F));
    }
    SECTION("a circle is a disc of its diameter around position minus origin") {
        CHECK(shot.at(-80.0F, -100.0F, 0, 255, 0));
        CHECK(shot.at(-63.0F, -100.0F, 0, 255, 0));
        CHECK(shot.black(-65.0F, -85.0F));
        CHECK(shot.at(-6.0F, -100.0F, 0, 255, 0));
        CHECK(shot.black(33.0F, -100.0F));
    }
    SECTION("scale stretches a circle into an ellipse") {
        CHECK(shot.at(355.0F, -100.0F, 0, 255, 0));
        CHECK(shot.black(340.0F, -88.0F));
    }
    SECTION("a higher shape layer is drawn over a later shape") {
        CHECK(shot.at(120.0F, -80.0F, 0, 0, 255));
        CHECK(shot.at(145.0F, -55.0F, 255, 0, 0));
    }
    SECTION("a hidden shape is not drawn") {
        CHECK(shot.black(200.0F, -80.0F));
    }
    SECTION("a shape takes its drawn color") {
        CHECK(shot.at(260.0F, -80.0F, 0, 0, 255));
    }

    SECTION("a line runs from position to `to` with its width") {
        CHECK(shot.at(-280.0F, 50.0F, 0, 255, 0));
        CHECK(shot.black(-280.0F, 55.0F));
        CHECK(shot.black(-175.0F, 50.0F));
        CHECK(shot.at(-50.0F, 50.0F, 0, 255, 0));
        CHECK(shot.black(-40.0F, 40.0F));
    }
    SECTION("a hidden line is not drawn") {
        CHECK(shot.black(100.0F, 50.0F));
    }
    SECTION("a line takes its drawn color") {
        CHECK(shot.at(290.0F, 50.0F, 0, 0, 255));
    }
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
