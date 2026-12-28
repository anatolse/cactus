// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_VISUAL_GENERATED_CPP
#include "editor_window.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace cactus_editor_test;

TEST_CASE("3D editor visual: the palette, the outline and a clean exit", "[editor][visual]") {
    Window window;
    const Vector2 middle{.x = static_cast<float>(GetScreenWidth()) / 2.0F, .y = static_cast<float>(GetScreenHeight()) / 2.0F};

    const Image open = window.shot("editor_volume_open");
    CHECK(same(GetImageColor(open, 1, 1), kBorder));
    CHECK(count_pixels(open, kFirstButton, WHITE) > 20);
    CHECK(count_pixels(open, whole(open), kOutline) == 0);

    window.click(Vector2{.x = 80.0F, .y = 53.0F});
    window.click(Vector2{.x = middle.x + 150.0F, .y = middle.y + 60.0F});
    const Image placed = window.shot("editor_volume_placed");
    CHECK(count_pixels(placed, whole(placed), kOutline) > 50);

    window.press(KEY_W);
    window.drag(Vector2{.x = middle.x + 150.0F, .y = middle.y + 50.0F}, Vector2{.x = middle.x - 200.0F, .y = middle.y + 50.0F});
    const Image moved = window.shot("editor_volume_moved");
    CHECK(count_pixels(moved, whole(moved), kOutline) > 50);

    window.press(KEY_F1);
    const Image closed = window.shot("editor_volume_closed");
    CHECK(count_pixels(closed, whole(closed), kBorder) == 0);
    CHECK(count_pixels(closed, whole(closed), kOutline) == 0);
    CHECK(count_pixels(closed, kFirstButton, WHITE) == 0);

    window.press(KEY_F1);
    const Image reopened = window.shot("editor_volume_reopened");
    CHECK(same(GetImageColor(reopened, 1, 1), kBorder));
    CHECK(count_pixels(reopened, kFirstButton, WHITE) > 20);

    for (const Image image : {open, placed, moved, closed, reopened}) {
        UnloadImage(image);
    }
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
