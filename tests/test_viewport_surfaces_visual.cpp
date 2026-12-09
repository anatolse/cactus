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

#include <catch2/catch_test_macros.hpp>
#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#include <raylib.h>
#include <rlgl.h>

#include <cstdlib>
#include <optional>
#include <string>

namespace {

namespace backend = cactus::runtime::entt_backend;
namespace vp      = cactus_gen::stdlib::camera::viewport;

const auto& slots() {
    return cactus_gen::detail::generated_named_slots().main;
}

// One window for the whole run: textures loaded for one GL context are not valid in the next.
struct Session {
    entt::registry registry;
    Image screen{};
    int width  = 0;
    int height = 0;

    Session() {
        const auto config = backend::generated_project_config();
        InitWindow(config.window_width, config.window_height, config.window_title);
        SetTargetFPS(config.target_fps);
        width  = GetScreenWidth();
        height = GetScreenHeight();
        backend::generated_init_project(registry);
        backend::generated_load_project(registry);
    }

    Session(const Session&)            = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&)                 = delete;
    Session& operator=(Session&&)      = delete;

    ~Session() {
        UnloadImage(screen);
        backend::release_render_resources();
        CloseWindow();
    }

    // Keeps the last frame's picture, read before EndDrawing: after the swap the back buffer may hold an older frame.
    void frames(int count) {
        for (int frame = 0; frame < count; ++frame) {
            BeginDrawing();
            ClearBackground(BLACK);
            backend::generated_inject_external_event(cactus_gen::stdlib::core::frameEvent{.dt = 1.0F / 60.0F});
            backend::generated_drain_external_events(registry);
            if (frame + 1 == count) {
                rlDrawRenderBatchActive();
                UnloadImage(screen);
                screen = LoadImageFromScreen();
            }
            EndDrawing();
        }
    }

    // The screen after `count` frames, saved for a look by hand.
    [[nodiscard]] Image shot(int count, const char* name) {
        frames(count);
        const std::string path = std::string(CACTUS_VISUAL_TEST_OUTPUT_DIR) + "/" + name + ".png";
        ExportImage(screen, path.c_str());
        return ImageCopy(screen);
    }

    // The pixel over a world point; the camera puts the world's origin at the screen's center.
    [[nodiscard]] Color at(const Image& image, float x, float y) const {
        return GetImageColor(image, (width / 2) + static_cast<int>(x), (height / 2) + static_cast<int>(y));
    }

    void water(bool on) {
        registry.patch<vp::Viewport>(slots().Game, [&](auto& written) { written.active = !on; });
        registry.patch<vp::Viewport>(slots().Scene, [&](auto& written) { written.active = on; });
        registry.patch<vp::Viewport>(slots().Water, [&](auto& written) { written.active = on; });
    }
};

std::optional<Session>& session_slot() {
    static std::optional<Session> slot;
    return slot;
}

Session& session() {
    auto& slot = session_slot();
    if (!slot.has_value()) {
        slot.emplace();
    }
    return *slot;
}

// The window closes while the runtime's statics still live, not at process exit.
class CloseSession : public Catch::EventListenerBase {
public:
    using Catch::EventListenerBase::EventListenerBase;

    void testRunEnded(const Catch::TestRunStats& /*stats*/) override {
        session_slot().reset();
    }
};

}  // namespace

CATCH_REGISTER_LISTENER(CloseSession)

TEST_CASE("viewport surfaces visual: the light mask darkens unlit places", "[example-behavior][surfaces][visual]") {
    auto& s     = session();
    Image night = s.shot(3, "viewport_surfaces_night");
    REQUIRE(night.data != nullptr);
    // A lamp stands on the red box; the blue box is far from both lamps.
    const Color lit  = s.at(night, -220.0F, -80.0F);
    const Color dark = s.at(night, 0.0F, 100.0F);
    UNSCOPED_INFO("lit " << static_cast<int>(lit.r) << " " << static_cast<int>(lit.g) << " " << static_cast<int>(lit.b)
                         << ", dark " << static_cast<int>(dark.r) << " " << static_cast<int>(dark.g) << " "
                         << static_cast<int>(dark.b));
    CHECK(lit.r > 180);
    CHECK(dark.b < 60);
    CHECK(dark.b > 0);
    UnloadImage(night);
}

TEST_CASE("viewport surfaces visual: the mask is half the screen's size", "[example-behavior][surfaces][visual]") {
    auto& s = session();
    const Texture2D mask = backend::viewport_surface_picture(slots().Mask);
    CHECK(mask.width == s.width / 2);
    CHECK(mask.height == s.height / 2);
}

TEST_CASE("viewport surfaces visual: the water look shifts the scene", "[example-behavior][surfaces][visual]") {
    auto& s     = session();
    Image plain = s.shot(1, "viewport_surfaces_plain");
    s.water(true);
    Image wavy = s.shot(3, "viewport_surfaces_water");
    s.water(false);
    REQUIRE(plain.data != nullptr);
    REQUIRE(wavy.data != nullptr);
    int changed = 0;
    int same    = 0;
    for (int y = 0; y < plain.height; y += 2) {
        for (int x = 0; x < plain.width; x += 2) {
            const Color a = GetImageColor(plain, x, y);
            const Color b = GetImageColor(wavy, x, y);
            const int difference = std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b);
            (difference > 30 ? changed : same) += 1;
        }
    }
    INFO("changed " << changed << ", same " << same);
    // Box edges move with the waves, and the rest of the picture still shows the same scene.
    CHECK(changed > 200);
    CHECK(same > changed);
    // The lit red box still shows through the water.
    CHECK(s.at(wavy, -220.0F, -80.0F).r > 150);
    UnloadImage(plain);
    UnloadImage(wavy);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
