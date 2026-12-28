#pragma once

// A real window driven by injected input. Include it after the generated code.

#include <raylib.h>
#include <rlgl.h>

#include <string>

namespace cactus_editor_test {

struct Window {
    entt::registry registry;

    Window() {
        namespace backend = cactus::runtime::entt_backend;
        const auto config = backend::generated_project_config();
        InitWindow(config.window_width, config.window_height, config.window_title);
        backend::generated_init_project(registry);
        backend::generated_load_project(registry);
        move(Vector2{.x = 5.0F, .y = 500.0F});
        frames(3);
    }
    Window(const Window&)            = delete;
    Window& operator=(const Window&) = delete;
    Window(Window&&)                 = delete;
    Window& operator=(Window&&)      = delete;
    ~Window() { CloseWindow(); }

    void frame() { draw(); EndDrawing(); }
    void frames(int count) {
        for (int i = 0; i < count; ++i) {
            frame();
        }
    }

    // Draws one more frame and returns it, saved as `<name>.png` too.
    Image shot(const std::string& name) {
        draw();
        rlDrawRenderBatchActive();
        const Image image = LoadImageFromScreen();
        ExportImage(image, (std::string(CACTUS_VISUAL_TEST_OUTPUT_DIR) + "/" + name + ".png").c_str());
        EndDrawing();
        return image;
    }

    void move(Vector2 to) { play(kMouseMove, static_cast<int>(to.x), static_cast<int>(to.y)); }
    void press(int key) {
        play(kKeyDown, key);
        frame();
        play(kKeyUp, key);
        frames(2);
    }
    void click(Vector2 at) { drag(at, at); }
    void drag(Vector2 from, Vector2 to, int button = MOUSE_BUTTON_LEFT) {
        constexpr int kSteps = 10;
        move(from);
        frame();
        play(kButtonDown, button);
        frame();
        for (int i = 1; i <= kSteps; ++i) {
            const float t = static_cast<float>(i) / kSteps;
            move(Vector2{.x = from.x + ((to.x - from.x) * t), .y = from.y + ((to.y - from.y) * t)});
            frame();
        }
        play(kButtonUp, button);
        frames(2);
    }
    void wheel(int steps) {
        play(kWheel, 0, steps);
        frames(2);
    }

private:
    // The numbers raylib gives its automation events.
    static constexpr unsigned kKeyUp      = 1;
    static constexpr unsigned kKeyDown    = 2;
    static constexpr unsigned kButtonUp   = 5;
    static constexpr unsigned kButtonDown = 6;
    static constexpr unsigned kMouseMove  = 7;
    static constexpr unsigned kWheel      = 8;

    static void play(unsigned type, int first, int second = 0) {
        AutomationEvent event{};
        event.type      = type;
        event.params[0] = first;
        event.params[1] = second;
        PlayAutomationEvent(event);
    }

    void draw() {
        namespace backend = cactus::runtime::entt_backend;
        BeginDrawing();
        ClearBackground(BLACK);
        backend::generated_inject_external_event(cactus_gen::stdlib::core::frameEvent{
            .dt = 1.0F / 60.0F, .delta = cactus::duration_from_seconds(1.0F / 60.0F)});
        backend::generated_drain_external_events(registry);
    }
};

inline bool same(Color left, Color right) {
    return left.r == right.r && left.g == right.g && left.b == right.b;
}

// How many pixels of the rectangle have the color.
inline int count_pixels(const Image& image, Rectangle area, Color color) {
    int count = 0;
    for (int y = static_cast<int>(area.y); y < static_cast<int>(area.y + area.height); ++y) {
        for (int x = static_cast<int>(area.x); x < static_cast<int>(area.x + area.width); ++x) {
            count += same(GetImageColor(image, x, y), color) ? 1 : 0;
        }
    }
    return count;
}

inline Rectangle whole(const Image& image) {
    return Rectangle{.x = 0.0F, .y = 0.0F, .width = static_cast<float>(image.width), .height = static_cast<float>(image.height)};
}

// The first palette button, whose label is white on a dark panel.
inline constexpr Rectangle kFirstButton{.x = 12.0F, .y = 42.0F, .width = 130.0F, .height = 20.0F};
inline constexpr Color kBorder{.r = 255, .g = 255, .b = 0, .a = 255};
inline constexpr Color kOutline{.r = 0, .g = 255, .b = 0, .a = 255};

}  // namespace cactus_editor_test
