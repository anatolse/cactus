// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_VISUAL_GENERATED_CPP
#error "CACTUS_VISUAL_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_VISUAL_GENERATED_CPP

#include <catch2/catch_test_macros.hpp>
#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#include "pixel_inspection.hpp"

#include <raylib.h>
#include <rlgl.h>

#include <optional>

namespace {

namespace backend = cactus::runtime::entt_backend;
namespace vp      = cactus_gen::stdlib::camera::viewport;

constexpr unsigned char kTolerance = 3;
constexpr int kSquareRow           = 100;

bool near(Color pixel, unsigned char r, unsigned char g, unsigned char b) {
    UNSCOPED_INFO("pixel r=" << static_cast<int>(pixel.r) << " g=" << static_cast<int>(pixel.g)
                             << " b=" << static_cast<int>(pixel.b) << ", expected " << static_cast<int>(r) << " "
                             << static_cast<int>(g) << " " << static_cast<int>(b));
    return cactus_visual_test::colors_close(pixel, Color{.r = r, .g = g, .b = b, .a = 255}, kTolerance);
}

const auto& slots() {
    return cactus_gen::detail::generated_named_slots().surface_order;
}

// One window for the whole run: textures loaded for one GL context are not valid in the next.
struct Session {
    entt::registry registry;
    Image screen{};

    Session() {
        const auto config = backend::generated_project_config();
        InitWindow(config.window_width, config.window_height, config.window_title);
        SetTargetFPS(config.target_fps);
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

    [[nodiscard]] Color screen_center() const {
        return GetImageColor(screen, screen.width / 2, screen.height / 2);
    }

    void set_source(CactusColor clear, int depth) {
        auto& port       = registry.get<vp::Viewport>(slots().Source);
        port.clear_color = clear;
        port.depth       = depth;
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

TEST_CASE("surface order visual: a surface read before its viewport draws shows the last frame",
          "[example-behavior][surfaces][visual]") {
    auto& s = session();
    s.set_source(CactusColor{.r = 1.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F}, 1);
    s.frames(2);
    CHECK(near(s.screen_center(), 255, 0, 0));
    s.set_source(CactusColor{.r = 0.0F, .g = 1.0F, .b = 0.0F, .a = 1.0F}, 1);
    s.frames(1);
    // Show draws first, so it still sees Source's red picture.
    CHECK(near(s.screen_center(), 255, 0, 0));
    s.frames(1);
    CHECK(near(s.screen_center(), 0, 255, 0));
}

TEST_CASE("surface order visual: a surface read after its viewport draws shows this frame",
          "[example-behavior][surfaces][visual]") {
    auto& s = session();
    s.set_source(CactusColor{.r = 0.0F, .g = 0.0F, .b = 1.0F, .a = 1.0F}, -5);
    s.frames(1);
    CHECK(near(s.screen_center(), 0, 0, 255));
}

TEST_CASE("surface order visual: a viewport that reads its own surface leaves a trail",
          "[example-behavior][surfaces][visual]") {
    auto& s = session();
    s.frames(20);
    const Texture2D picture = backend::viewport_surface_picture(slots().Echo);
    REQUIRE(picture.id != 0);
    Image image = LoadImageFromTexture(picture);
    ImageFlipVertical(&image);
    const auto x = static_cast<int>(s.registry.get<cactus_gen::surface_order::Mover>(slots().Square).x);
    CHECK(near(GetImageColor(image, x - 8, kSquareRow), 255, 255, 255));
    int fading = 0;
    int last   = 255;
    bool falls = true;
    for (int left = x - 12; left > 0; --left) {
        const int value = GetImageColor(image, left, kSquareRow).r;
        fading += value > 10 && value < 245 ? 1 : 0;
        falls = falls && value <= last + kTolerance;
        last  = value;
    }
    // Above and below the square's row nothing was ever drawn.
    CHECK(near(GetImageColor(image, x, kSquareRow + 40), 0, 0, 0));
    UnloadImage(image);
    CHECK(fading > 10);
    CHECK(falls);
}

TEST_CASE("surface order visual: a surface follows a window resize", "[example-behavior][surfaces][visual]") {
    auto& s = session();
    SetWindowSize(640, 360);
    s.frames(3);
    REQUIRE(GetScreenWidth() == 640);
    const Texture2D picture = backend::viewport_surface_picture(slots().Echo);
    CHECK(picture.width == 640);
    CHECK(picture.height == 360);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
