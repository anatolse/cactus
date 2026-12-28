#pragma once

// Mouse and keyboard steps of an editor session. Include it after the generated code.

#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <array>
#include <vector>

namespace cactus_editor_test {

namespace editor = cactus_gen::stdlib::editor;
using View       = cactus_gen::stdlib::camera::viewport::Viewport;

struct Session {
    entt::registry registry;

    Session() {
        cactus_raylib_fake::reset();
        cactus_raylib_fake::set_window_ready(true);
        cactus_raylib_fake::set_screen_size(800, 600);
        cactus::runtime::entt_backend::reset_pointer_router_state();
        cactus_headless_test::init_and_load(registry);
        frame();
        frame();
    }

    void frame() { cactus_headless_test::drive_frame(registry); }

    void press(int key) {
        cactus_raylib_fake::set_key_pressed_this_frame(key, true);
        frame();
        cactus_raylib_fake::set_key_pressed_this_frame(key, false);
        frame();
    }

    void mouse_down(Vector2 at, int button = MOUSE_BUTTON_LEFT) {
        cactus_raylib_fake::set_mouse_position(at);
        cactus_raylib_fake::set_mouse_button_pressed_this_frame(button, true);
        cactus_raylib_fake::set_mouse_button_down(button, true);
        frame();
        cactus_raylib_fake::set_mouse_button_pressed_this_frame(button, false);
    }

    void mouse_move(Vector2 to, Vector2 by) {
        cactus_raylib_fake::set_mouse_position(to);
        cactus_raylib_fake::set_mouse_delta(by);
        frame();
        cactus_raylib_fake::set_mouse_delta(Vector2{.x = 0.0F, .y = 0.0F});
    }

    void mouse_up(int button = MOUSE_BUTTON_LEFT) {
        cactus_raylib_fake::set_mouse_button_down(button, false);
        cactus_raylib_fake::set_mouse_button_released_this_frame(button, true);
        frame();
        cactus_raylib_fake::set_mouse_button_released_this_frame(button, false);
        frame();
    }

    void click(Vector2 at) {
        mouse_down(at);
        mouse_up();
    }

    [[nodiscard]] editor::EditorState& state() {
        return registry.get<editor::EditorState>(registry.view<editor::EditorState>().front());
    }

    [[nodiscard]] std::vector<entt::entity> selected() {
        const auto view = registry.view<editor::EditorSelected>();
        return {view.begin(), view.end()};
    }

    [[nodiscard]] std::size_t open_views() {
        std::size_t count = 0;
        for (const auto [entity, view] : registry.view<View>().each()) {
            count += view.active ? 1U : 0U;
        }
        return count;
    }

    [[nodiscard]] std::size_t palette_size() { return registry.view<editor::PaletteItem>().size(); }
};

// The centers of the first two palette buttons.
inline constexpr std::array kPaletteButton{Vector2{.x = 80.0F, .y = 53.0F}, Vector2{.x = 80.0F, .y = 83.0F}};

}  // namespace cactus_editor_test
