// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace {

namespace backend = cactus::runtime::entt_backend;
namespace fake    = cactus_raylib_fake;
namespace vp      = cactus_gen::stdlib::camera::viewport;

constexpr int kScreenWidth  = 800;
constexpr int kScreenHeight = 400;
constexpr float kEverywhere = 0.0F;
constexpr float kLeftOnly   = 100.0F;
constexpr float kMaskOnly   = 200.0F;

// Where a call was drawn: a screen region by its scissor's x, or a surface by its picture size.
struct Target {
    bool surface = false;
    int x        = 0;
    int width    = 0;
    int height   = 0;

    auto operator<=>(const Target&) const = default;
};

constexpr Target kLeft{.x = 0};
constexpr Target kRight{.x = kScreenWidth / 2};

struct Draws {
    std::map<Target, std::vector<float>> sprites;
    std::map<Target, std::vector<float>> boxes;
    std::map<Target, std::vector<std::string>> labels;
    std::vector<fake::RecordedCall> outside;  // draws neither in a scissor nor in a surface
    std::vector<Target> order;                // targets in the order they began
};

Draws draws_of_frame() {
    Draws draws;
    std::optional<Target> current;
    for (const auto& entry : fake::call_log()) {
        if (const auto* scissor = std::get_if<fake::RecordedBeginScissorMode>(&entry)) {
            current = Target{.x = scissor->x};
            draws.order.push_back(*current);
        } else if (const auto* texture = std::get_if<fake::RecordedBeginTextureMode>(&entry)) {
            current = Target{.surface = true, .width = texture->target.texture.width, .height = texture->target.texture.height};
            draws.order.push_back(*current);
        } else if (std::holds_alternative<fake::RecordedEndScissorMode>(entry) ||
                   std::holds_alternative<fake::RecordedEndTextureMode>(entry)) {
            current.reset();
        } else if (const auto* sprite = std::get_if<fake::RecordedDrawTexturePro>(&entry)) {
            current ? draws.sprites[*current].push_back(sprite->dest.x) : draws.outside.push_back(entry);
        } else if (const auto* box = std::get_if<fake::RecordedDrawRectanglePro>(&entry)) {
            current ? draws.boxes[*current].push_back(box->rec.x) : draws.outside.push_back(entry);
        } else if (const auto* label = std::get_if<fake::RecordedDrawTextPro>(&entry)) {
            current ? draws.labels[*current].push_back(label->text) : draws.outside.push_back(entry);
        }
    }
    return draws;
}

bool has(const std::map<Target, std::vector<float>>& draws, const Target& target, float x) {
    const auto found = draws.find(target);
    return found != draws.end() && std::ranges::any_of(found->second, [&](float drawn) { return std::abs(drawn - x) < 0.5F; });
}

int rows_of(const std::string& rule) {
    for (const auto& entry : backend::render_debug_state().drawing_rule_draws) {
        if (entry.rule == rule) {
            return entry.rows;
        }
    }
    return 0;
}

int dot_rows() {
    return rows_of("Dots");
}

struct World {
    entt::registry registry;

    World() {
        fake::reset();
        fake::set_window_ready(true);
        fake::set_screen_size(kScreenWidth, kScreenHeight);
        backend::release_render_resources();
        cactus_headless_test::init_and_load(registry);
        frame(2);
    }

    void frame(int count = 1) {
        for (int i = 0; i < count; ++i) {
            fake::clear_call_log();
            cactus_headless_test::drive_frame(registry);
        }
    }

    static const auto& slots() {
        return cactus_gen::detail::generated_named_slots().viewport_selection;
    }

    void drop_mask() {
        fake::set_key_pressed_this_frame(KEY_D, true);
        frame();
        fake::set_key_pressed_this_frame(KEY_D, false);
        REQUIRE_FALSE(registry.valid(slots().Mask));
    }

    [[nodiscard]] static Target mask() {
        const auto picture = backend::viewport_surface_picture(slots().Mask);
        return Target{.surface = true, .width = picture.width, .height = picture.height};
    }
};

}  // namespace

TEST_CASE("viewport surfaces: a surface viewport draws off screen at its scaled size",
          "[runtime][codegen-entt][stdlib-render][surfaces]") {
    World world;
    const auto draws = draws_of_frame();
    CHECK(world.mask() == Target{.surface = true, .width = kScreenWidth / 2, .height = kScreenHeight / 2});
    CHECK(draws.outside.empty());
    CHECK(has(draws.boxes, world.mask(), kMaskOnly));
    for (const auto& target : {kLeft, kRight}) {
        CHECK_FALSE(has(draws.boxes, target, kMaskOnly));
    }
}

TEST_CASE("viewport surfaces: viewports draw in depth order", "[runtime][codegen-entt][stdlib-render][surfaces]") {
    World world;
    REQUIRE(draws_of_frame().order == std::vector<Target>{world.mask(), kLeft, kRight});
    world.registry.get<vp::Viewport>(World::slots().Mask).depth = 5;
    world.frame();
    CHECK(draws_of_frame().order == std::vector<Target>{kLeft, kRight, world.mask()});
}

TEST_CASE("viewport surfaces: a surface that does not clear starts from its last picture",
          "[runtime][codegen-entt][stdlib-render][surfaces]") {
    World world;
    world.registry.get<vp::Viewport>(World::slots().Mask).clear = false;
    const auto last = backend::viewport_surface_picture(World::slots().Mask);
    world.frame();
    bool in_mask       = false;
    bool copied_first  = false;
    bool cleared       = false;
    bool drew_anything = false;
    for (const auto& entry : fake::call_log()) {
        if (const auto* texture = std::get_if<fake::RecordedBeginTextureMode>(&entry)) {
            in_mask = texture->target.texture.width == kScreenWidth / 2;
        } else if (std::holds_alternative<fake::RecordedEndTextureMode>(entry)) {
            in_mask = false;
        } else if (const auto* copy = std::get_if<fake::RecordedDrawTexturePro>(&entry); in_mask && copy != nullptr) {
            copied_first = copied_first || (!drew_anything && copy->texture.id == last.id);
            drew_anything = true;
        } else if (in_mask && std::holds_alternative<fake::RecordedClearBackground>(entry)) {
            cleared = true;
        }
    }
    CHECK(copied_first);
    CHECK_FALSE(cleared);
    CHECK(backend::viewport_surface_picture(World::slots().Mask).id != last.id);
}

TEST_CASE("viewport surfaces: a surface follows the screen size and its scale",
          "[runtime][codegen-entt][stdlib-render][surfaces]") {
    World world;
    fake::set_screen_size(1000, 600);
    world.frame();
    CHECK(world.mask() == Target{.surface = true, .width = 500, .height = 300});
    CHECK(draws_of_frame().order.front() == world.mask());
    world.registry.get<vp::Surface>(World::slots().Mask).scale = 0.001F;
    world.frame();
    CHECK(world.mask() == Target{.surface = true, .width = 1, .height = 1});
}

TEST_CASE("viewport surfaces: OnlyIn and Exclusive choose what sprites, shapes and labels draw where",
          "[runtime][codegen-entt][stdlib-render][surfaces]") {
    World world;
    const auto draws = draws_of_frame();
    const auto mask  = world.mask();
    for (const auto* kind : {&draws.sprites, &draws.boxes}) {
        CHECK(has(*kind, kLeft, kEverywhere));
        CHECK(has(*kind, kRight, kEverywhere));
        CHECK_FALSE(has(*kind, mask, kEverywhere));
        CHECK(has(*kind, kLeft, kLeftOnly));
        CHECK_FALSE(has(*kind, kRight, kLeftOnly));
        CHECK_FALSE(has(*kind, mask, kLeftOnly));
        CHECK(has(*kind, mask, kMaskOnly));
        CHECK_FALSE(has(*kind, kLeft, kMaskOnly));
        CHECK_FALSE(has(*kind, kRight, kMaskOnly));
    }
    const auto labels = [&](const Target& target) {
        const auto found = draws.labels.find(target);
        auto words       = found == draws.labels.end() ? std::vector<std::string>{} : found->second;
        std::ranges::sort(words);
        return words;
    };
    CHECK(labels(kLeft) == std::vector<std::string>{"everywhere", "left"});
    CHECK(labels(kRight) == std::vector<std::string>{"everywhere"});
    CHECK(labels(mask) == std::vector<std::string>{"mask"});
}

TEST_CASE("viewport surfaces: OnlyIn and Exclusive choose a drawing rule's rows",
          "[runtime][codegen-entt][stdlib-render][surfaces]") {
    World world;
    // Left: everywhere and left; Right: everywhere; Mask: mask.
    CHECK(dot_rows() == 4);
}

TEST_CASE("viewport surfaces: a drawing rule reads a surface", "[runtime][codegen-entt][stdlib-render][surfaces]") {
    World world;
    const auto before = backend::perf_counters().drawing_textures;
    world.frame();
    // A named surface is bound once per draw, in each of the three viewports.
    CHECK(backend::perf_counters().drawing_textures - before == 3);
    // Thumb is drawn in Left and in Right.
    CHECK(rows_of("Previews") == 2);
    CHECK(backend::viewport_surface_picture(World::slots().Mask).id != 0);
}

TEST_CASE("viewport surfaces: an entity whose viewport is destroyed loses OnlyIn",
          "[runtime][codegen-entt][stdlib-render][surfaces]") {
    World world;
    const auto& slots = World::slots();
    world.drop_mask();
    world.frame(2);
    CHECK_FALSE(world.registry.all_of<vp::OnlyIn>(slots.BoxInMask));
    CHECK(world.registry.all_of<vp::OnlyIn>(slots.BoxInLeft));
    const auto draws = draws_of_frame();
    CHECK(has(draws.boxes, kLeft, kMaskOnly));
    CHECK(has(draws.boxes, kRight, kMaskOnly));
    CHECK(draws.order == std::vector<Target>{kLeft, kRight});
    // Left: everywhere, left and the former mask dot; Right: everywhere and the former mask dot.
    CHECK(dot_rows() == 5);
    CHECK(backend::viewport_surface_picture(slots.Mask).id == 0);
}

TEST_CASE("viewport surfaces: a surface is released when its viewport loses Surface",
          "[runtime][codegen-entt][stdlib-render][surfaces]") {
    World world;
    world.registry.remove<vp::Surface>(World::slots().Mask);
    world.frame();
    CHECK(backend::viewport_surface_picture(World::slots().Mask).id == 0);
    const auto draws = draws_of_frame();
    CHECK(draws.order == std::vector<Target>{Target{.x = 0}, kLeft, kRight});
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
