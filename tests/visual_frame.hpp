#pragma once

// Drives the generated program in a real-GL window for visual tests.
// Include after the generated translation unit.

#include <entt/entt.hpp>
#include <raylib.h>

#include <string>

namespace cactus_visual_test {

inline void draw_frame(entt::registry& registry, const Color background) {
    BeginDrawing();
    ClearBackground(background);
    cactus::runtime::entt_backend::generated_inject_external_event(
        cactus_gen::stdlib::core::frameEvent{.dt = 1.0F / 60.0F});
    cactus::runtime::entt_backend::generated_drain_external_events(registry);
    EndDrawing();
}

// Draws twice, because TakeScreenshot reads the buffer drawn most recently.
inline Image capture(entt::registry& registry, const std::string& path, const Color background) {
    draw_frame(registry, background);
    draw_frame(registry, background);
    TakeScreenshot(path.c_str());
    return LoadImage(path.c_str());
}

}  // namespace cactus_visual_test
