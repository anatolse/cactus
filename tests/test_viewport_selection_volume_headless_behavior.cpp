// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/fake_raylib_assertions.hpp"

#include <catch2/catch_test_macros.hpp>

#include <variant>
#include <vector>

namespace {

namespace backend = cactus::runtime::entt_backend;
namespace fake    = cactus_raylib_fake;

using TextLabel = cactus_gen::stdlib::render::text::TextLabel;

constexpr Vector3 kBlockEverywhere{.x = -2.0F, .y = 0.0F, .z = 0.0F};
constexpr Vector3 kBlockInLeft{.x = 0.0F, .y = 0.0F, .z = 0.0F};
constexpr Vector3 kBlockInMask{.x = 2.0F, .y = 0.0F, .z = 0.0F};
constexpr Vector3 kFigureEverywhere{.x = -2.0F, .y = 0.0F, .z = -3.0F};
constexpr Vector3 kFigureInLeft{.x = 0.0F, .y = 0.0F, .z = -3.0F};
constexpr Vector3 kFigureInMask{.x = 2.0F, .y = 0.0F, .z = -3.0F};

// Mesh draws logged while a render texture is the target.
std::vector<Matrix> mesh_draws_in_surface() {
    std::vector<Matrix> draws;
    bool inside = false;
    for (const auto& entry : fake::call_log()) {
        if (std::holds_alternative<fake::RecordedBeginTextureMode>(entry)) {
            inside = true;
        } else if (std::holds_alternative<fake::RecordedEndTextureMode>(entry)) {
            inside = false;
        } else if (const auto* mesh = std::get_if<fake::RecordedDrawMesh>(&entry); mesh != nullptr && inside) {
            draws.push_back(mesh->transform);
        }
    }
    return draws;
}

// One frame's mesh draws in each viewport; the screen is 800 pixels wide.
struct ViewDraws {
    std::vector<Matrix> left  = fake::mesh_draws_in_scissor(0);
    std::vector<Matrix> right = fake::mesh_draws_in_scissor(400);
    std::vector<Matrix> mask  = mesh_draws_in_surface();
};

struct World {
    entt::registry registry;

    explicit World(bool window_ready = true) {
        fake::reset();
        fake::set_window_ready(window_ready);
        fake::set_screen_size(800, 400);
        backend::release_render_resources();
        backend::generated_init_project(registry);
        backend::generated_load_project(registry);
        frame(3);
    }

    void frame(int count = 1) {
        for (int i = 0; i < count; ++i) {
            fake::clear_call_log();
            backend::generated_inject_external_event(cactus_gen::stdlib::core::frameEvent{.dt = 1.0F / 60.0F});
            backend::generated_drain_external_events(registry);
        }
    }

    static const auto& slots() {
        return cactus_gen::detail::generated_named_slots().viewport_selection_volume;
    }
};

}  // namespace

TEST_CASE("viewport selection: OnlyIn and Exclusive choose where meshes and models draw",
          "[runtime][codegen-entt][stdlib-render][surfaces]") {
    World world;
    const ViewDraws draws;
    for (const auto position : {kBlockEverywhere, kFigureEverywhere}) {
        CHECK(fake::has_draw_at(draws.left, position));
        CHECK(fake::has_draw_at(draws.right, position));
        CHECK_FALSE(fake::has_draw_at(draws.mask, position));
    }
    for (const auto position : {kBlockInLeft, kFigureInLeft}) {
        CHECK(fake::has_draw_at(draws.left, position));
        CHECK_FALSE(fake::has_draw_at(draws.right, position));
        CHECK_FALSE(fake::has_draw_at(draws.mask, position));
    }
    for (const auto position : {kBlockInMask, kFigureInMask}) {
        CHECK_FALSE(fake::has_draw_at(draws.left, position));
        CHECK_FALSE(fake::has_draw_at(draws.right, position));
        CHECK(fake::has_draw_at(draws.mask, position));
    }
}

TEST_CASE("viewport selection: OnlyIn and Exclusive choose where 3D labels are submitted",
          "[runtime][codegen-entt][stdlib-render][surfaces]") {
    World world(false);
    for (const auto entity : {World::slots().LabelEverywhere, World::slots().LabelInLeft, World::slots().LabelInMask}) {
        world.registry.patch<TextLabel>(entity, [&](auto& written) { written.visible = true; });
    }
    const int before = backend::render_debug_state().submitted_texts_3d;
    world.frame();
    // Left: everywhere and left; Right: everywhere; Mask: mask.
    CHECK(backend::render_debug_state().submitted_texts_3d - before == 4);
}

TEST_CASE("viewport selection: a volume entity whose viewport is destroyed is drawn everywhere",
          "[runtime][codegen-entt][stdlib-render][surfaces]") {
    World world;
    fake::set_key_pressed_this_frame(KEY_D, true);
    world.frame();
    fake::set_key_pressed_this_frame(KEY_D, false);
    REQUIRE_FALSE(world.registry.valid(World::slots().Mask));
    world.frame(2);
    const ViewDraws draws;
    CHECK(draws.mask.empty());
    CHECK(fake::has_draw_at(draws.left, kBlockInMask));
    CHECK(fake::has_draw_at(draws.right, kBlockInMask));
    CHECK_FALSE(fake::has_draw_at(draws.right, kBlockInLeft));
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
