// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

namespace {

constexpr float kFrameDt = 1.0F / 60.0F;

template <typename Trait>
entt::entity only_entity(entt::registry& registry) {
    const auto view = registry.view<Trait>();
    REQUIRE(view.size() == 1);
    return *view.begin();
}

template <typename Trait>
std::size_t count(entt::registry& registry) {
    return registry.view<Trait>().size();
}

// Game-wide state lives on the named `Game` entity, not on the player.
template <typename Trait>
constexpr bool carries_game_over = requires(Trait trait) { trait.game_over; } || requires(Trait trait) {
    trait.game_over_count;
};
static_assert(!carries_game_over<cactus_gen::main::Player>);

cactus_gen::main::Match& match_state(entt::registry& registry) {
    const auto game = cactus_gen::detail::generated_named_slots().main.Game;
    REQUIRE(registry.all_of<cactus_gen::main::Match>(game));
    return registry.get<cactus_gen::main::Match>(game);
}

void end_match(entt::registry& registry) {
    registry.patch<cactus_gen::main::Match>(cactus_gen::detail::generated_named_slots().main.Game,
                                           [](auto& match) { match.over = true; });
}

entt::entity crosshair_hud() {
    return cactus_gen::detail::generated_named_slots().main.CrosshairHud;
}

entt::entity game_over_hud() {
    return cactus_gen::detail::generated_named_slots().main.GameOverHud;
}

entt::entity isolate_single_enemy(entt::registry& registry) {
    const auto enemies =
        registry.view<cactus_gen::main::Enemy, cactus_gen::stdlib::transform::volume::WorldTransform>();
    REQUIRE(enemies.begin() != enemies.end());
    const auto seeker = *enemies.begin();
    for (const auto enemy : enemies) {
        if (enemy != seeker) {
            registry.destroy(enemy);
        }
    }
    return seeker;
}

void drive_frames(entt::registry& registry, const int count) {
    for (int frame = 0; frame < count; ++frame) {
        cactus_headless_test::drive_frame(registry, kFrameDt);
    }
}

float horizontal_distance(const Vector3 left, const Vector3 right) {
    const float dx = left.x - right.x;
    const float dz = left.z - right.z;
    return std::sqrt(dx * dx + dz * dz);
}

bool same_color(const CactusColor left, const Color right) {
    const Color bytes = to_raylib_color(left);
    return bytes.r == right.r && bytes.g == right.g && bytes.b == right.b && bytes.a == right.a;
}

// Enemies are grounded at torso height on their own entity (collision
// capsule center); the rendered model (ModelRenderer/ModelAnimator) lives on
// a child EnemyVisual entity whose LocalTransform offsets it down by
// half_height, so the visible mesh's feet-anchored origin lands on the floor.
// Tests that assert on rendering state look it up through the Parent relation.
entt::entity enemy_visual_of(entt::registry& registry, const entt::entity enemy) {
    for (const auto visual : registry.view<cactus_gen::main::EnemyVisual, cactus_gen::stdlib::core::Parent>()) {
        if (registry.get<cactus_gen::stdlib::core::Parent>(visual).parent == enemy) {
            return visual;
        }
    }
    return entt::null;
}

void check_quat(const Quat actual, const Quat expected) {
    CHECK(actual.x == Catch::Approx(expected.x).margin(1e-4F));
    CHECK(actual.y == Catch::Approx(expected.y).margin(1e-4F));
    CHECK(actual.z == Catch::Approx(expected.z).margin(1e-4F));
    CHECK(actual.w == Catch::Approx(expected.w).margin(1e-4F));
}

}  // namespace

TEST_CASE("first-person arena headless: authored arena, player camera, HUD, and initial wave load",
          "[runtime][codegen-entt][first-person-arena]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    CHECK(cactus_raylib_fake::cursor_captured());
    CHECK(count<cactus_gen::main::Floor>(registry) == 1);
    CHECK(count<cactus_gen::main::PerimeterWall>(registry) == 4);
    CHECK(count<cactus_gen::main::BuildingWall>(registry) == 6);
    CHECK(count<cactus_gen::main::Stair>(registry) == 8);
    CHECK(count<cactus_gen::main::BuildingRoof>(registry) == 1);
    CHECK(count<cactus_gen::main::RobotSpawnPoint>(registry) == 2);
    CHECK(count<cactus_gen::main::KnightSpawnPoint>(registry) == 2);
    CHECK(count<cactus_gen::main::RobotEnemy>(registry) == 2);
    CHECK(count<cactus_gen::main::KnightEnemy>(registry) == 2);
    CHECK(count<cactus_gen::main::EnemyLife::Hunting>(registry) == 4);

    const auto player = only_entity<cactus_gen::main::Player>(registry);
    CHECK(registry.all_of<cactus_gen::stdlib::physics::volume::Collider,
                          cactus_gen::stdlib::physics::volume::CapsuleCollider>(player));
    const auto camera = only_entity<cactus_gen::main::CameraRig>(registry);
    REQUIRE(registry.all_of<cactus_gen::stdlib::core::Parent>(camera));
    CHECK(registry.get<cactus_gen::stdlib::core::Parent>(camera).parent == player);
    CHECK(registry.all_of<cactus_gen::stdlib::camera::volume::Camera, cactus_gen::stdlib::camera::viewport::Viewport>(
        camera));
    CHECK(same_color(registry.get<cactus_gen::stdlib::camera::viewport::Viewport>(camera).clear_color,
                     Color{.r = 72, .g = 144, .b = 224, .a = 255}));

    const auto floor = only_entity<cactus_gen::main::Floor>(registry);
    CHECK(same_color(registry.get<cactus_gen::stdlib::render::meshes::Renderer>(floor).color,
                     Color{.r = 64, .g = 64, .b = 64, .a = 255}));
    const auto perimeter =
        registry.view<cactus_gen::main::PerimeterWall, cactus_gen::stdlib::render::meshes::Renderer>();
    REQUIRE(perimeter.begin() != perimeter.end());
    CHECK(same_color(perimeter.template get<cactus_gen::stdlib::render::meshes::Renderer>(*perimeter.begin()).color,
                     Color{.r = 192, .g = 192, .b = 192, .a = 255}));
    const auto building = registry.view<cactus_gen::main::BuildingWall, cactus_gen::stdlib::render::meshes::Renderer>();
    REQUIRE(building.begin() != building.end());
    CHECK(same_color(building.template get<cactus_gen::stdlib::render::meshes::Renderer>(*building.begin()).color,
                     Color{.r = 128, .g = 80, .b = 32, .a = 255}));

    const auto crosshair = crosshair_hud();
    const auto game_over = game_over_hud();
    CHECK(registry.get<cactus_gen::stdlib::render::text::ScreenLabel>(crosshair).visible);
    CHECK_FALSE(registry.get<cactus_gen::stdlib::render::text::ScreenLabel>(game_over).visible);
}

TEST_CASE("first-person arena headless: enemy visuals are grounded at floor level, not the collision capsule center",
          "[runtime][codegen-entt][first-person-arena][grounding]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto enemies =
        registry.view<cactus_gen::main::Enemy, cactus_gen::stdlib::transform::volume::WorldTransform>();
    REQUIRE(count<cactus_gen::main::Enemy>(registry) == 4);
    for (const auto enemy : enemies) {
        const auto& root_transform = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(enemy);
        // The collision/grounding root stays at torso height (floor + half
        // height) so wall separation, player-contact, and bullet-hit checks
        // keep working against a stable reference.
        CHECK(root_transform.position.y == Catch::Approx(0.9F).margin(0.01F));

        const auto visual = enemy_visual_of(registry, enemy);
        REQUIRE(registry.valid(visual));
        REQUIRE(registry.all_of<cactus_gen::stdlib::render::models::ModelRenderer,
                                cactus_gen::stdlib::render::models::ModelAnimator>(visual));
        const auto& visual_transform = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(visual);
        // The rendered (feet-anchored) model is offset down by half_height,
        // so its composed world position lands on the floor, not floating at
        // the capsule's center.
        CHECK(visual_transform.position.x == Catch::Approx(root_transform.position.x).margin(0.001F));
        CHECK(visual_transform.position.y == Catch::Approx(0.0F).margin(0.01F));
        CHECK(visual_transform.position.z == Catch::Approx(root_transform.position.z).margin(0.001F));

        const auto& animator = registry.get<cactus_gen::stdlib::render::models::ModelAnimator>(visual);
        CHECK(animator.playing);
        // Animator speed is derived from movement speed (kind.speed /
        // kind.run_reference_speed in main.cactus) rather than a fixed 1.0,
        // so a future change to
        // either enemy's movement speed can't silently desync its clip's
        // stride from its translation again.
        if (registry.all_of<cactus_gen::main::RobotEnemy>(enemy)) {
            CHECK(animator.clip == 6);
            CHECK(animator.speed == Catch::Approx(3.0F / 3.5F).margin(0.001F));
        } else {
            REQUIRE(registry.all_of<cactus_gen::main::KnightEnemy>(enemy));
            CHECK(animator.clip == 4);
            CHECK(animator.speed == Catch::Approx(3.3F / 3.5F).margin(0.001F));
        }
    }
}

TEST_CASE("first-person arena headless: enemy models follow their moving bodies by propagation",
          "[runtime][codegen-entt][first-person-arena][grounding]") {
    namespace quat = cactus::runtime::stdlib::math::quat;
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);
    drive_frames(registry, 20);

    for (const auto enemy :
         registry.view<cactus_gen::main::Enemy, cactus_gen::stdlib::transform::volume::WorldTransform>()) {
        const auto& root  = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(enemy);
        const auto visual = enemy_visual_of(registry, enemy);
        REQUIRE(registry.valid(visual));
        const auto& local  = registry.get<cactus_gen::stdlib::transform::volume::LocalTransform>(visual);
        const auto& model  = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(visual);
        const auto& facing = registry.get<cactus_gen::main::Enemy>(enemy);
        CHECK(local.position.y == Catch::Approx(-0.9F));
        CHECK(model.position.x == Catch::Approx(root.position.x).margin(1e-4F));
        CHECK(model.position.y == Catch::Approx(root.position.y - 0.9F).margin(1e-4F));
        CHECK(model.position.z == Catch::Approx(root.position.z).margin(1e-4F));
        check_quat(root.rotation, quat::from_euler(0.0F, facing.facing_yaw, 0.0F));
        check_quat(model.rotation, quat::from_euler(0.0F, facing.facing_yaw + facing.kind.visual_yaw_offset, 0.0F));
    }
}

TEST_CASE("first-person arena headless: each corner spawner produces an independent ten-second wave",
          "[runtime][codegen-entt][first-person-arena][spawning]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);
    REQUIRE(count<cactus_gen::main::Enemy>(registry) == 4);

    // Enemies now move at a believable run pace (fast enough to cross the
    // arena well within one ten-second spawn interval), so this
    // timing-focused test periodically teleports every live enemy out of
    // pursuit range: reaching the player would end the game and stop
    // spawning before the assertion below, which is testing spawn timing,
    // not combat outcome. 61 chunks of 10 frames matches the original
    // 610-frame (~10.17s) window.
    for (int chunk = 0; chunk < 61; ++chunk) {
        drive_frames(registry, 10);
        for (const auto enemy :
             registry.view<cactus_gen::main::Enemy, cactus_gen::stdlib::transform::volume::WorldTransform>()) {
            registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(enemy, [&](auto& written) {
                written.position = Vector3{.x = 100.0F, .y = 0.9F, .z = 100.0F};
            });
        }
    }
    CHECK(count<cactus_gen::main::RobotEnemy>(registry) == 4);
    CHECK(count<cactus_gen::main::KnightEnemy>(registry) == 4);
}

TEST_CASE("first-person arena headless: facing-relative movement, seeking, wall separation, and stairs work",
          "[runtime][codegen-entt][first-person-arena][movement]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto player      = only_entity<cactus_gen::main::Player>(registry);
    auto& player_transform = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(player);
    const auto seeker      = isolate_single_enemy(registry);
    // Player sits away from the world origin along x as well as z: a seeker
    // walking toward the origin (the world_position live-read bug) would
    // also see its raw distance-to-player shrink from here, since the
    // origin lies further along the same z direction. Only a real chase of
    // the player keeps the seeker's x converged on the player's x instead
    // of drifting toward zero.
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = 5.0F, .y = 0.9F, .z = 8.0F}; });
    auto& seeker_transform      = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(seeker);
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(seeker, [&](auto& written) { written.position = Vector3{.x = 5.0F, .y = 0.9F, .z = 12.0F}; });
    const float distance_before = horizontal_distance(player_transform.position, seeker_transform.position);
    drive_frames(registry, 30);
    CHECK(horizontal_distance(player_transform.position, seeker_transform.position) < distance_before);
    CHECK(seeker_transform.position.x == Catch::Approx(5.0F).margin(0.05F));

    registry.destroy(seeker);
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = 0.0F, .y = 0.9F, .z = -14.35F}; });
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.rotation = QuaternionIdentity(); });
    cactus_raylib_fake::set_key_down(KEY_W, true);
    drive_frames(registry, 60);
    cactus_raylib_fake::set_key_down(KEY_W, false);
    CHECK(player_transform.position.z >= -14.41F);

    // Heading diagonally into the same wall keeps the motion along it.
    auto& camera_state        = registry.get<cactus_gen::stdlib::camera::volume::FirstPersonCamera>(player);
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = 0.0F, .y = 0.9F, .z = -14.35F}; });
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.rotation = QuaternionFromEuler(0.0F, 0.78539816F, 0.0F); });
    registry.patch<cactus_gen::stdlib::camera::volume::FirstPersonCamera>(player, [&](auto& written) { written.yaw = 0.78539816F; });
    cactus_raylib_fake::set_key_down(KEY_W, true);
    drive_frames(registry, 30);
    cactus_raylib_fake::set_key_down(KEY_W, false);
    CHECK(player_transform.position.z >= -14.41F);
    CHECK(player_transform.position.x < -1.0F);

    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = 8.4F, .y = 0.9F, .z = 0.0F}; });
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.rotation = QuaternionFromEuler(0.0F, 1.57079633F, 0.0F); });
    registry.patch<cactus_gen::stdlib::camera::volume::FirstPersonCamera>(player, [&](auto& written) { written.yaw = 1.57079633F; });
    cactus_raylib_fake::set_key_down(KEY_W, true);
    drive_frames(registry, 100);
    cactus_raylib_fake::set_key_down(KEY_W, false);
    CHECK(player_transform.position.x < 4.0F);
    CHECK(player_transform.position.y == Catch::Approx(4.9F).margin(0.05F));
    CHECK(registry.get<cactus_gen::stdlib::physics::volume::CharacterBody>(player).grounded);

    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = 0.0F, .y = 0.9F, .z = 8.0F}; });
    registry.patch<cactus_gen::stdlib::camera::volume::FirstPersonCamera>(player, [&](auto& written) { written.yaw = 0.0F; });
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.rotation = QuaternionIdentity(); });
    cactus_raylib_fake::set_mouse_delta(Vector2{.x = -785.3982F, .y = -2000.0F});
    cactus_raylib_fake::set_key_down(KEY_W, true);
    cactus_headless_test::drive_frame(registry, kFrameDt);
    cactus_raylib_fake::set_key_down(KEY_W, false);
    cactus_raylib_fake::set_mouse_delta(Vector2{});
    CHECK(player_transform.position.x < 0.0F);
    CHECK(std::abs(player_transform.position.x) > std::abs(player_transform.position.z - 8.0F));
    CHECK(camera_state.pitch <= 1.45F);
    CHECK(camera_state.pitch >= -1.45F);
}

TEST_CASE("first-person arena headless: player falls gradually off a ledge instead of teleporting",
          "[runtime][codegen-entt][first-person-arena][movement][jump]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto player      = only_entity<cactus_gen::main::Player>(registry);
    auto& player_transform = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(player);
    // Off the roof's footprint (x in [-4,4], z in [-4,4]) and away from the
    // exterior stairs (around x in [4.25,7.75], z = 0), so the only surface
    // below is the arena floor several meters down.
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = 4.5F, .y = 4.9F, .z = -10.0F}; });

    cactus_headless_test::drive_frame(registry, kFrameDt);
    CHECK(player_transform.position.y > 4.5F);

    drive_frames(registry, 90);
    CHECK(player_transform.position.y == Catch::Approx(0.9F).margin(0.05F));
    CHECK(registry.get<cactus_gen::stdlib::physics::volume::CharacterBody>(player).grounded);
}

TEST_CASE("first-person arena headless: player jumps while grounded and cannot re-trigger mid-air",
          "[runtime][codegen-entt][first-person-arena][movement][jump]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto player          = only_entity<cactus_gen::main::Player>(registry);
    auto& player_transform     = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(player);
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = 0.0F, .y = 0.9F, .z = 8.0F}; });
    auto& body                 = registry.get<cactus_gen::stdlib::physics::volume::CharacterBody>(player);

    cactus_raylib_fake::set_key_pressed_this_frame(KEY_SPACE, true);
    cactus_headless_test::drive_frame(registry, kFrameDt);
    cactus_raylib_fake::set_key_pressed_this_frame(KEY_SPACE, false);
    CHECK(player_transform.position.y > 0.95F);
    CHECK_FALSE(body.grounded);
    const float velocity_after_first_press = body.velocity.y;

    // A second press while still airborne must not re-trigger the impulse:
    // velocity should keep decaying from gravity, not jump back up.
    cactus_raylib_fake::set_key_pressed_this_frame(KEY_SPACE, true);
    cactus_headless_test::drive_frame(registry, kFrameDt);
    cactus_raylib_fake::set_key_pressed_this_frame(KEY_SPACE, false);
    CHECK(body.velocity.y < velocity_after_first_press);

    drive_frames(registry, 90);
    CHECK(player_transform.position.y == Catch::Approx(0.9F).margin(0.05F));
    CHECK(body.grounded);
}

TEST_CASE("first-person arena headless: enemy steers around a wall directly blocking its path",
          "[runtime][codegen-entt][first-person-arena][ai]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto player      = only_entity<cactus_gen::main::Player>(registry);
    auto& player_transform = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(player);
    const auto seeker      = isolate_single_enemy(registry);

    // BuildingNorthLeft spans x in [-4,-1], z in [-4.15,-3.85] — solid, with
    // no door there (the door gap is x in (-1,1)). Player and seeker sit
    // perfectly aligned through it on the x axis with zero tangential
    // offset, so a naive straight-line pursuit drives directly into the wall
    // face and, absent steering, gets pushed back to the same spot every
    // tick with nothing to break the symmetry.
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = -2.5F, .y = 0.9F, .z = 0.0F}; });
    auto& seeker_transform       = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(seeker);
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(seeker, [&](auto& written) { written.position = Vector3{.x = -2.5F, .y = 0.9F, .z = -8.0F}; });
    const Vector3 seeker_start   = seeker_transform.position;
    const float distance_before  = horizontal_distance(player_transform.position, seeker_transform.position);

    drive_frames(registry, 600);

    const float traveled = horizontal_distance(seeker_start, seeker_transform.position);
    CHECK(traveled > 1.0F);
    CHECK(horizontal_distance(player_transform.position, seeker_transform.position) < distance_before * 0.5F);
}

TEST_CASE("first-person arena headless: enemy vaults a low obstacle instead of only walking around it",
          "[runtime][codegen-entt][first-person-arena][ai][jump]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto player      = only_entity<cactus_gen::main::Player>(registry);
    auto& player_transform = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(player);
    const auto seeker      = isolate_single_enemy(registry);

    // LowBarrier spans x in [-1.5,1.5], z in [4.75,5.25], height 0.8 —
    // taller than PLAYER_STEP_HEIGHT (not auto-steppable) but short enough
    // to clear with a jump. Player and seeker sit aligned through its
    // center.
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = 0.0F, .y = 0.9F, .z = 9.0F}; });
    auto& seeker_transform      = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(seeker);
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(seeker, [&](auto& written) { written.position = Vector3{.x = 0.0F, .y = 0.9F, .z = 1.0F}; });
    const float distance_before = horizontal_distance(player_transform.position, seeker_transform.position);

    using Animator       = cactus_gen::stdlib::render::models::ModelAnimator;
    const auto visual    = enemy_visual_of(registry, seeker);
    const auto& kind     = registry.get<cactus_gen::main::Enemy>(seeker).kind;
    const auto& animator = registry.get<Animator>(visual);
    int clip_changes     = 0;
    float max_height     = seeker_transform.position.y;
    for (int frame = 0; frame < 600; ++frame) {
        const int clip = animator.clip;
        drive_frames(registry, 1);
        max_height = std::max(max_height, seeker_transform.position.y);
        if (animator.clip != clip) {
            ++clip_changes;
            CHECK(animator.clip == (clip == kind.run_clip ? kind.jump_clip : kind.run_clip));
            CHECK(animator.time <= 2.0F * kFrameDt);
        }
        CHECK(registry.get<cactus_gen::main::Enemy>(seeker).is_vaulting == (animator.clip == kind.jump_clip));
    }

    CHECK(max_height > 1.2F);
    CHECK(clip_changes >= 2);
    CHECK(animator.clip == kind.run_clip);
    CHECK(horizontal_distance(player_transform.position, seeker_transform.position) < distance_before * 0.5F);
}

TEST_CASE("first-person arena headless: enemy does not try to vault a wall too tall to clear",
          "[runtime][codegen-entt][first-person-arena][ai][jump]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto player      = only_entity<cactus_gen::main::Player>(registry);
    const auto seeker      = isolate_single_enemy(registry);

    // Same aligned-through-a-wall setup as the steering test (BuildingNorthLeft,
    // 4m tall — clearly too tall to vault), but here checking height instead
    // of steering: the enemy must never jump at it.
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = -2.5F, .y = 0.9F, .z = 0.0F}; });
    auto& seeker_transform    = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(seeker);
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(seeker, [&](auto& written) { written.position = Vector3{.x = -2.5F, .y = 0.9F, .z = -8.0F}; });

    float max_height = seeker_transform.position.y;
    for (int chunk = 0; chunk < 60; ++chunk) {
        drive_frames(registry, 10);
        max_height = std::max(max_height, seeker_transform.position.y);
    }

    CHECK(max_height < 1.1F);
}

TEST_CASE("first-person arena headless: bullets follow aim, serialize contacts, and drive the death fade",
          "[runtime][codegen-entt][first-person-arena][projectile]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto enemies =
        registry.view<cactus_gen::main::Enemy, cactus_gen::stdlib::transform::volume::WorldTransform>();
    REQUIRE(count<cactus_gen::main::Enemy>(registry) >= 2);
    auto iterator          = enemies.begin();
    const auto first_enemy = *iterator;
    ++iterator;
    const auto second_enemy = *iterator;
    for (const auto enemy : enemies) {
        registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(enemy, [&](auto& written) {
            written.position = Vector3{.x = 12.0F, .y = 0.9F, .z = 12.0F};
        });
    }
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(first_enemy, [&](auto& written) {
        written.position = Vector3{.x = 0.0F, .y = 0.9F, .z = 8.5F};
    });
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(second_enemy, [&](auto& written) {
        written.position = Vector3{.x = 0.0F, .y = 0.9F, .z = 8.5F};
    });

    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, true);
    cactus_headless_test::drive_frame(registry, kFrameDt);
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, false);
    const auto bullets = registry.view<cactus_gen::main::Bullet>();
    REQUIRE(bullets.size() == 1);
    const auto velocity = bullets.template get<cactus_gen::main::Bullet>(*bullets.begin()).velocity;
    CHECK(velocity.x == Catch::Approx(0.0F).margin(0.001F));
    CHECK(velocity.z < 0.0F);

    const auto bullet_position =
        registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(*bullets.begin()).position;
    const auto contact_position = Vector3{.x = bullet_position.x + velocity.x * kFrameDt,
                                          .y = bullet_position.y + velocity.y * kFrameDt,
                                          .z = bullet_position.z + velocity.z * kFrameDt};
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(first_enemy, [&](auto& written) { written.position = contact_position; });
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(second_enemy, [&](auto& written) { written.position = contact_position; });
    cactus_headless_test::drive_frame(registry, kFrameDt);
    CHECK(count<cactus_gen::main::Bullet>(registry) == 0);
    const auto dying       = registry.view<cactus_gen::main::Enemy>();
    const auto dying_count = std::ranges::count_if(
        dying, [&](const auto enemy) { return registry.all_of<cactus_gen::main::EnemyLife::Dying>(enemy); });
    CHECK(dying_count == 1);

    entt::entity dying_enemy = entt::null;
    for (const auto enemy : dying) {
        if (registry.all_of<cactus_gen::main::EnemyLife::Dying>(enemy)) {
            dying_enemy = enemy;
        } else {
            registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(enemy, [&](auto& written) {
                written.position = Vector3{.x = 12.0F, .y = 0.9F, .z = 12.0F};
            });
        }
    }
    REQUIRE(registry.valid(dying_enemy));
    const auto dying_visual = enemy_visual_of(registry, dying_enemy);
    REQUIRE(registry.valid(dying_visual));
    // The death animation clip actually plays (not frozen): a type-specific
    // death clip starts from time 0 and keeps advancing while dying.
    const auto& dying_animator = registry.get<cactus_gen::stdlib::render::models::ModelAnimator>(dying_visual);
    CHECK(dying_animator.playing);
    if (registry.all_of<cactus_gen::main::RobotEnemy>(dying_enemy)) {
        CHECK(dying_animator.clip == 1);
    } else {
        REQUIRE(registry.all_of<cactus_gen::main::KnightEnemy>(dying_enemy));
        CHECK(dying_animator.clip == 6);
    }
    const auto root_rotation =
        registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(dying_enemy).rotation;
    const auto death_start_rotation =
        registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(dying_visual).rotation;
    drive_frames(registry, 28);
    REQUIRE(registry.valid(dying_enemy));
    const auto& halfway = registry.get<cactus_gen::main::Enemy>(dying_enemy);
    CHECK(cactus::seconds(registry.get<cactus_gen::main::EnemyLife::Dying>(dying_enemy).elapsed) == Catch::Approx(0.5F).margin(0.08F));
    const auto alpha = registry.get<cactus_gen::stdlib::render::models::ModelRenderer>(dying_visual).color.a;
    CHECK(alpha >= 100.0F / 255.0F);
    CHECK(alpha <= 155.0F / 255.0F);
    // The model tips over; the collision root keeps its yaw.
    check_quat(registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(dying_enemy).rotation,
               root_rotation);
    check_quat(registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(dying_visual).rotation,
               cactus::runtime::stdlib::math::quat::from_euler(
                   halfway.death_pitch, halfway.facing_yaw + halfway.kind.visual_yaw_offset, 0.0F));
    const auto halfway_rotation =
        registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(dying_visual).rotation;
    const float rotation_change =
        std::abs(halfway_rotation.x - death_start_rotation.x) + std::abs(halfway_rotation.y - death_start_rotation.y) +
        std::abs(halfway_rotation.z - death_start_rotation.z) + std::abs(halfway_rotation.w - death_start_rotation.w);
    CHECK(rotation_change > 0.1F);

    drive_frames(registry, 35);
    CHECK_FALSE(registry.valid(dying_enemy));
}

TEST_CASE("first-person arena headless: game over is exactly once, terminal, and releases cursor",
          "[runtime][codegen-entt][first-person-arena][game-over]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto player      = only_entity<cactus_gen::main::Player>(registry);
    auto& player_transform = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(player);
    const auto enemy =
        *registry.view<cactus_gen::main::Enemy, cactus_gen::stdlib::transform::volume::WorldTransform>().begin();
    auto& enemy_transform    = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(enemy);
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(enemy, [&](auto& written) { written.position = player_transform.position; });
    cactus_headless_test::drive_frame(registry, kFrameDt);

    const auto& state = match_state(registry);
    CHECK(state.over);
    CHECK(state.over_count == 1);
    CHECK_FALSE(cactus_raylib_fake::cursor_captured());
    const auto crosshair = crosshair_hud();
    const auto label     = game_over_hud();
    CHECK_FALSE(registry.get<cactus_gen::stdlib::render::text::ScreenLabel>(crosshair).visible);
    CHECK(registry.get<cactus_gen::stdlib::render::text::ScreenLabel>(label).visible);
    CHECK(registry.get<cactus_gen::stdlib::render::text::ScreenLabel>(label).text == "GAME OVER");

    const Vector3 frozen_player   = player_transform.position;
    const Vector3 frozen_enemy    = enemy_transform.position;
    const auto frozen_enemy_count = count<cactus_gen::main::Enemy>(registry);
    cactus_raylib_fake::set_key_down(KEY_W, true);
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, true);
    drive_frames(registry, 610);
    CHECK(horizontal_distance(player_transform.position, frozen_player) == Catch::Approx(0.0F));
    CHECK(horizontal_distance(enemy_transform.position, frozen_enemy) == Catch::Approx(0.0F));
    CHECK(count<cactus_gen::main::Bullet>(registry) == 0);
    CHECK(count<cactus_gen::main::Enemy>(registry) == frozen_enemy_count);
    CHECK(match_state(registry).over_count == 1);
}

namespace {

constexpr float kBodyContact = 0.7F;    // ENEMY_RADIUS + PLAYER_RADIUS
constexpr float kHurtboxReach = 0.1F;  // HURTBOX_REACH

// Fires one bullet from the player and returns it.
entt::entity fire_bullet(entt::registry& registry) {
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, true);
    cactus_headless_test::drive_frame(registry, kFrameDt);
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, false);
    const auto bullets = registry.view<cactus_gen::main::Bullet>();
    REQUIRE(bullets.size() == 1);
    return *bullets.begin();
}

// A host that writes trait fields itself, as these tests do, tells the runtime
// so its persistent pair indexes see the new values.
void moved_by_host(entt::registry& registry) {
    cactus::runtime::entt_backend::announce_world_changed(registry);
}

// An enemy without a CharacterBody doesn't move, so it stays where a test puts it.
entt::entity still_enemy(entt::registry& registry) {
    const auto enemy = isolate_single_enemy(registry);
    registry.remove<cactus_gen::stdlib::physics::volume::CharacterBody>(enemy);
    return enemy;
}

}  // namespace

TEST_CASE("first-person arena headless: an enemy catches the player at contact, not before",
          "[runtime][codegen-entt][first-person-arena][game-over][rule-keep]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto player         = only_entity<cactus_gen::main::Player>(registry);
    auto& player_transform    = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(player);
    const auto seeker      = isolate_single_enemy(registry);
    auto& seeker_transform    = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(seeker);
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = 5.0F, .y = 0.9F, .z = 8.0F}; });
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(seeker, [&](auto& written) { written.position = Vector3{.x = 5.0F, .y = 0.9F, .z = 4.0F}; });

    for (int frame = 0; frame < 300 && !match_state(registry).over; ++frame) {
        cactus_headless_test::drive_frame(registry, kFrameDt);
        const float distance = horizontal_distance(player_transform.position, seeker_transform.position);
        // Both bodies are solid, so the enemy stops at the player.
        CHECK(distance >= kBodyContact - 0.02F);
        CHECK(registry.all_of<cactus_gen::main::Caught>(player) == match_state(registry).over);
        if (!match_state(registry).over) {
            continue;
        }
        CHECK(distance <= kBodyContact + kHurtboxReach + 0.01F);
    }
    CHECK(match_state(registry).over);
    CHECK(match_state(registry).over_count == 1);
}

TEST_CASE("first-person arena headless: a dying enemy can't catch the player",
          "[runtime][codegen-entt][first-person-arena][game-over][rule-keep]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto player        = only_entity<cactus_gen::main::Player>(registry);
    const auto enemy       = still_enemy(registry);
    const auto bullet      = fire_bullet(registry);
    const auto bullet_from   = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(bullet).position;
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(enemy, [&](auto& written) { written.position = Vector3{.x = bullet_from.x, .y = 0.9F, .z = bullet_from.z - 3.0F}; });
    moved_by_host(registry);
    for (int frame = 0; frame < 20 && !registry.all_of<cactus_gen::main::EnemyLife::Dying>(enemy); ++frame) {
        cactus_headless_test::drive_frame(registry, kFrameDt);
    }
    REQUIRE(registry.all_of<cactus_gen::main::EnemyLife::Dying>(enemy));

    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(enemy, [&](auto& written) { written.position = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(player).position; });
    moved_by_host(registry);
    drive_frames(registry, 20);
    CHECK_FALSE(registry.all_of<cactus_gen::main::Caught>(player));
    CHECK_FALSE(match_state(registry).over);
}

TEST_CASE("first-person arena headless: a dying enemy hit again keeps its death progress",
          "[runtime][codegen-entt][first-person-arena][exclusive-states]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto enemy       = still_enemy(registry);
    const auto bullet      = fire_bullet(registry);
    const auto bullet_from = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(bullet).position;
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(enemy, [&](auto& written) {
        written.position = Vector3{.x = bullet_from.x, .y = 0.9F, .z = bullet_from.z - 3.0F};
    });
    moved_by_host(registry);
    for (int frame = 0; frame < 20 && !registry.all_of<cactus_gen::main::EnemyLife::Dying>(enemy); ++frame) {
        cactus_headless_test::drive_frame(registry, kFrameDt);
    }
    REQUIRE(registry.all_of<cactus_gen::main::EnemyLife::Dying>(enemy));
    drive_frames(registry, 10);
    const auto elapsed    = registry.get<cactus_gen::main::EnemyLife::Dying>(enemy).elapsed;
    const auto visual     = enemy_visual_of(registry, enemy);
    const float clip_time = registry.get<cactus_gen::stdlib::render::models::ModelAnimator>(visual).time;
    REQUIRE(cactus::seconds(elapsed) > 0.1F);

    // Delivered straight to the enemy, as a bullet's hit would be.
    auto& activation  = cactus::runtime::entt_backend::generated_scheduler_state().activation;
    activation.active = true;
    cactus::runtime::entt_backend::generated_dispatch_event(registry, cactus_gen::main::EnemyHitEvent{}, enemy);
    cactus::runtime::entt_backend::generated_drain_event_cascade(registry);
    cactus::runtime::entt_backend::generated_commit_activation(registry);
    activation.active = false;

    REQUIRE(registry.all_of<cactus_gen::main::EnemyLife::Dying>(enemy));
    CHECK(registry.get<cactus_gen::main::EnemyLife::Dying>(enemy).elapsed == elapsed);
    CHECK(registry.get<cactus_gen::stdlib::render::models::ModelAnimator>(visual).time >= clip_time);
    cactus_headless_test::drive_frame(registry, kFrameDt);
    CHECK(registry.get<cactus_gen::main::EnemyLife::Dying>(enemy).elapsed > elapsed);
}

TEST_CASE("first-person arena headless: bullets hit an enemy's body, not its hurtbox",
          "[runtime][codegen-entt][first-person-arena][projectile]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto enemy       = still_enemy(registry);
    auto& enemy_transform  = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(enemy);
    const auto bullet      = fire_bullet(registry);
    const auto bullet_from = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(bullet).position;
    // Past the body's reach but inside the hurtbox's.
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(enemy, [&](auto& written) { written.position = Vector3{.x = bullet_from.x + 0.52F, .y = 0.9F, .z = bullet_from.z - 2.0F}; });
    moved_by_host(registry);
    drive_frames(registry, 12);
    CHECK_FALSE(registry.all_of<cactus_gen::main::EnemyLife::Dying>(enemy));
    REQUIRE(registry.valid(bullet));
    CHECK(registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(bullet).position.z <
          enemy_transform.position.z);
}

TEST_CASE("first-person arena headless: camera world pose follows the player's position, yaw, and pitch",
          "[runtime][codegen-entt][first-person-arena][camera]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto player      = only_entity<cactus_gen::main::Player>(registry);
    const auto camera      = only_entity<cactus_gen::main::CameraRig>(registry);
    auto& player_transform = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(player);

    constexpr float kYaw      = 0.8F;
    constexpr float kPitch    = -0.3F;
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = 3.0F, .y = 0.9F, .z = -5.0F}; });
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.rotation = QuaternionFromEuler(0.0F, kYaw, 0.0F); });
    registry.patch<cactus_gen::stdlib::camera::volume::FirstPersonCamera>(player, [&](auto& written) { written.yaw = kYaw; });
    registry.patch<cactus_gen::stdlib::camera::volume::FirstPersonCamera>(player, [&](auto& written) { written.pitch = kPitch; });
    cactus_headless_test::drive_frame(registry, kFrameDt);

    const auto& camera_transform     = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(camera);
    constexpr float kCameraEyeHeight = 0.65F;
    CHECK(camera_transform.position.x == Catch::Approx(player_transform.position.x).margin(0.001F));
    CHECK(camera_transform.position.y == Catch::Approx(player_transform.position.y + kCameraEyeHeight).margin(0.001F));
    CHECK(camera_transform.position.z == Catch::Approx(player_transform.position.z).margin(0.001F));

    const auto expected_rotation =
        QuaternionMultiply(QuaternionFromEuler(0.0F, kYaw, 0.0F), QuaternionFromEuler(kPitch, 0.0F, 0.0F));
    const auto expected_forward =
        Vector3RotateByQuaternion(Vector3{.x = 0.0F, .y = 0.0F, .z = -1.0F}, QuaternionNormalize(expected_rotation));
    const auto actual_forward = Vector3RotateByQuaternion(Vector3{.x = 0.0F, .y = 0.0F, .z = -1.0F},
                                                          QuaternionNormalize(camera_transform.rotation));
    CHECK(actual_forward.x == Catch::Approx(expected_forward.x).margin(0.01F));
    CHECK(actual_forward.y == Catch::Approx(expected_forward.y).margin(0.01F));
    CHECK(actual_forward.z == Catch::Approx(expected_forward.z).margin(0.01F));
}

TEST_CASE("first-person arena headless: unloading also releases cursor",
          "[runtime][codegen-entt][first-person-arena][cursor]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);
    REQUIRE(cactus_raylib_fake::cursor_captured());
    cactus_headless_test::dispatch_unload_event(registry);
    CHECK_FALSE(cactus_raylib_fake::cursor_captured());
}

TEST_CASE("first-person arena headless: Escape releases cursor capture without ending play",
          "[runtime][codegen-entt][first-person-arena][cursor]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);
    REQUIRE(cactus_raylib_fake::cursor_captured());
    const auto player = only_entity<cactus_gen::main::Player>(registry);
    REQUIRE(registry.get<cactus_gen::main::Player>(player).cursor_captured);

    cactus_raylib_fake::set_key_pressed_this_frame(KEY_ESCAPE, true);
    cactus_headless_test::drive_frame(registry, kFrameDt);
    cactus_raylib_fake::set_key_pressed_this_frame(KEY_ESCAPE, false);

    CHECK_FALSE(cactus_raylib_fake::cursor_captured());
    CHECK_FALSE(registry.get<cactus_gen::main::Player>(player).cursor_captured);
    CHECK_FALSE(match_state(registry).over);
}

TEST_CASE("first-person arena headless: a primary click while released recaptures the cursor without also firing",
          "[runtime][codegen-entt][first-person-arena][cursor]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);
    const auto player = only_entity<cactus_gen::main::Player>(registry);

    cactus_raylib_fake::set_key_pressed_this_frame(KEY_ESCAPE, true);
    cactus_headless_test::drive_frame(registry, kFrameDt);
    cactus_raylib_fake::set_key_pressed_this_frame(KEY_ESCAPE, false);
    REQUIRE_FALSE(cactus_raylib_fake::cursor_captured());

    const auto bullets_before = count<cactus_gen::main::Bullet>(registry);
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, true);
    cactus_headless_test::drive_frame(registry, kFrameDt);
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, false);

    CHECK(cactus_raylib_fake::cursor_captured());
    CHECK(registry.get<cactus_gen::main::Player>(player).cursor_captured);
    CHECK(count<cactus_gen::main::Bullet>(registry) == bullets_before);
}

TEST_CASE("first-person arena headless: the arena is lit by exactly one enabled directional sun light",
          "[runtime][codegen-entt][first-person-arena][lighting]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto lights = registry.view<cactus_gen::stdlib::render::meshes::DirectionalLight>();
    REQUIRE(lights.size() == 1);
    CHECK(registry.get<cactus_gen::stdlib::render::meshes::DirectionalLight>(*lights.begin()).enabled);
}

TEST_CASE("first-person arena headless: cursor_captured stays consistent with actual capture state across game over",
          "[runtime][codegen-entt][first-person-arena][cursor][game-over]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto player      = only_entity<cactus_gen::main::Player>(registry);
    auto& player_transform = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(player);
    const auto enemy =
        *registry.view<cactus_gen::main::Enemy, cactus_gen::stdlib::transform::volume::WorldTransform>().begin();
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(enemy, [&](auto& written) { written.position = player_transform.position; });
    cactus_headless_test::drive_frame(registry, kFrameDt);

    REQUIRE(match_state(registry).over);
    CHECK_FALSE(cactus_raylib_fake::cursor_captured());
    CHECK_FALSE(registry.get<cactus_gen::main::Player>(player).cursor_captured);
}

TEST_CASE("first-person arena headless: pressing R after game over fully restarts the arena",
          "[runtime][codegen-entt][first-person-arena][restart]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto player            = only_entity<cactus_gen::main::Player>(registry);
    auto& player_transform       = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(player);
    auto& camera_state           = registry.get<cactus_gen::stdlib::camera::volume::FirstPersonCamera>(player);
    const Vector3 spawn_position = player_transform.position;
    const Quat spawn_rotation    = player_transform.rotation;

    // Fire a bullet, then walk an enemy into the player to trigger game
    // over, so both a live Bullet and live Enemy entity exist at restart
    // time (bullets are never respawned, unlike enemies).
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, true);
    cactus_headless_test::drive_frame(registry, kFrameDt);
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, false);
    REQUIRE(count<cactus_gen::main::Bullet>(registry) == 1);

    const auto pre_restart_enemy =
        *registry.view<cactus_gen::main::Enemy, cactus_gen::stdlib::transform::volume::WorldTransform>().begin();
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(pre_restart_enemy, [&](auto& written) {
        written.position = player_transform.position;
    });
    cactus_headless_test::drive_frame(registry, kFrameDt);
    REQUIRE(match_state(registry).over);
    REQUIRE(match_state(registry).over_count == 1);

    // Disturb the player's transform/camera as if they'd wandered before
    // dying, proving restart actually resets it instead of it already
    // happening to sit at spawn.
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = 5.0F, .y = 2.0F, .z = -3.0F}; });
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.rotation = QuaternionFromEuler(0.0F, 1.0F, 0.0F); });
    registry.patch<cactus_gen::stdlib::camera::volume::FirstPersonCamera>(player, [&](auto& written) { written.yaw = 1.0F; });
    registry.patch<cactus_gen::stdlib::camera::volume::FirstPersonCamera>(player, [&](auto& written) { written.pitch = 0.4F; });

    cactus_raylib_fake::set_key_pressed_this_frame(KEY_R, true);
    cactus_headless_test::drive_frame(registry, kFrameDt);
    cactus_raylib_fake::set_key_pressed_this_frame(KEY_R, false);

    const auto& state = match_state(registry);
    CHECK_FALSE(state.over);
    CHECK(state.over_count == 1);
    CHECK(registry.get<cactus_gen::main::Player>(player).cursor_captured);
    CHECK(cactus_raylib_fake::cursor_captured());
    CHECK(player_transform.position.x == Catch::Approx(spawn_position.x));
    CHECK(player_transform.position.y == Catch::Approx(spawn_position.y));
    CHECK(player_transform.position.z == Catch::Approx(spawn_position.z));
    CHECK(player_transform.rotation.x == Catch::Approx(spawn_rotation.x));
    CHECK(player_transform.rotation.y == Catch::Approx(spawn_rotation.y));
    CHECK(player_transform.rotation.z == Catch::Approx(spawn_rotation.z));
    CHECK(player_transform.rotation.w == Catch::Approx(spawn_rotation.w));
    CHECK(camera_state.yaw == Catch::Approx(0.0F));
    CHECK(camera_state.pitch == Catch::Approx(0.0F));

    // The specific pre-restart enemy is gone and no bullets remain. Enemy
    // spawn points also resume on the same immediate-first-wave schedule as
    // a fresh game start (their countdown resets to 0.0, same as game load),
    // so a full fresh wave already exists after this same restart frame.
    CHECK_FALSE(registry.valid(pre_restart_enemy));
    CHECK(count<cactus_gen::main::Bullet>(registry) == 0);
    CHECK(count<cactus_gen::main::Enemy>(registry) == 4);

    const auto crosshair = crosshair_hud();
    const auto label     = game_over_hud();
    CHECK(registry.get<cactus_gen::stdlib::render::text::ScreenLabel>(crosshair).visible);
    CHECK_FALSE(registry.get<cactus_gen::stdlib::render::text::ScreenLabel>(label).visible);
}

TEST_CASE("first-person arena headless: R has no effect while the game is not over",
          "[runtime][codegen-entt][first-person-arena][restart]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    const auto player             = only_entity<cactus_gen::main::Player>(registry);
    auto& player_transform        = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(player);
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = 5.0F, .y = 0.9F, .z = -3.0F}; });
    const auto enemy_count_before = count<cactus_gen::main::Enemy>(registry);

    cactus_raylib_fake::set_key_pressed_this_frame(KEY_R, true);
    cactus_headless_test::drive_frame(registry, kFrameDt);
    cactus_raylib_fake::set_key_pressed_this_frame(KEY_R, false);

    CHECK_FALSE(match_state(registry).over);
    CHECK(player_transform.position.x == Catch::Approx(5.0F));
    CHECK(player_transform.position.z == Catch::Approx(-3.0F));
    CHECK(count<cactus_gen::main::Enemy>(registry) == enemy_count_before);
}

TEST_CASE("first-person arena headless: overlapping live enemies of any kind are pushed apart",
          "[runtime][codegen-entt][first-person-arena][separation]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    // End the game so SeekPlayer no-ops and only the controller's push-out
    // moves these two enemies below.
    end_match(registry);

    const auto robot =
        *registry.view<cactus_gen::main::RobotEnemy, cactus_gen::stdlib::transform::volume::WorldTransform>().begin();
    const auto knight =
        *registry.view<cactus_gen::main::KnightEnemy, cactus_gen::stdlib::transform::volume::WorldTransform>().begin();
    for (const auto enemy : registry.view<cactus_gen::main::Enemy>()) {
        if (enemy != robot && enemy != knight) {
            registry.destroy(enemy);
        }
    }

    auto& robot_transform     = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(robot);
    auto& knight_transform    = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(knight);
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(robot, [&](auto& written) { written.position = Vector3{.x = 0.0F, .y = 0.9F, .z = 0.0F}; });
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(knight, [&](auto& written) { written.position = Vector3{.x = 0.1F, .y = 0.9F, .z = 0.0F}; });
    const float radius_sum    = registry.get<cactus_gen::stdlib::physics::volume::CapsuleCollider>(robot).radius +
                                registry.get<cactus_gen::stdlib::physics::volume::CapsuleCollider>(knight).radius;

    drive_frames(registry, 10);
    CHECK(horizontal_distance(robot_transform.position, knight_transform.position) >= radius_sum - 0.001F);
}

TEST_CASE("first-person arena headless: a dying enemy does not participate in separation",
          "[runtime][codegen-entt][first-person-arena][separation]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);

    end_match(registry);

    const auto enemies =
        registry.view<cactus_gen::main::Enemy, cactus_gen::stdlib::transform::volume::WorldTransform>();
    auto iterator            = enemies.begin();
    const auto live          = *iterator;
    ++iterator;
    const auto dying_enemy = *iterator;
    for (const auto enemy : registry.view<cactus_gen::main::Enemy>()) {
        if (enemy != live && enemy != dying_enemy) {
            registry.destroy(enemy);
        }
    }
    // Set outside a commit, so do what StartDying would.
    cactus::runtime::entt_backend::enter_state<cactus_gen::main::EnemyLife, 1>(
        registry, dying_enemy, cactus_gen::main::EnemyLife::Dying{});
    registry.patch<cactus_gen::stdlib::physics::volume::Collider>(dying_enemy, [&](auto& written) { written.layer = 0; });
    registry.patch<cactus_gen::stdlib::physics::volume::Collider>(dying_enemy, [&](auto& written) { written.mask = 1; });

    auto& live_transform     = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(live);
    auto& dying_transform    = registry.get<cactus_gen::stdlib::transform::volume::WorldTransform>(dying_enemy);
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(live, [&](auto& written) { written.position = Vector3{.x = 0.0F, .y = 0.9F, .z = 0.0F}; });
    registry.patch<cactus_gen::stdlib::transform::volume::WorldTransform>(dying_enemy, [&](auto& written) { written.position = Vector3{.x = 0.1F, .y = 0.9F, .z = 0.0F}; });

    drive_frames(registry, 10);
    CHECK(live_transform.position.x == Catch::Approx(0.0F).margin(0.001F));
    CHECK(live_transform.position.z == Catch::Approx(0.0F).margin(0.001F));
    CHECK(dying_transform.position.x == Catch::Approx(0.1F).margin(0.001F));
    CHECK(dying_transform.position.z == Catch::Approx(0.0F).margin(0.001F));
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)

// ── Swept bullets ───────────────────────────────────────────────────────────

namespace {

// Stages bullet scenarios high above the arena, clear of its geometry.
constexpr float kSkyY = 20.0F;

using WorldTransform = cactus_gen::stdlib::transform::volume::WorldTransform;

entt::entity fire_one_bullet(entt::registry& registry) {
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, true);
    cactus_headless_test::drive_frame(registry, kFrameDt);
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, false);
    const auto bullets = registry.view<cactus_gen::main::Bullet>();
    REQUIRE(bullets.size() == 1);
    return *bullets.begin();
}

void aim(entt::registry& registry, entt::entity bullet, Vector3 position, Vector3 velocity) {
    registry.patch<WorldTransform>(bullet, [&](auto& written) { written.position = position; });
    registry.patch<cactus_gen::main::Bullet>(bullet, [&](auto& written) { written.velocity = velocity; });
}

// Reuses one perimeter wall as a free-standing box.
entt::entity place_wall(entt::registry& registry, Vector3 position, Vector3 size) {
    const auto wall = *registry.view<cactus_gen::main::PerimeterWall>().begin();
    registry.patch<WorldTransform>(wall, [&](auto& written) { written.position = position; });
    registry.patch<cactus_gen::stdlib::physics::volume::BoxCollider>(wall, [&](auto& written) { written.size = size; });
    return wall;
}

bool is_dying(entt::registry& registry, entt::entity enemy) {
    return registry.all_of<cactus_gen::main::EnemyLife::Dying>(enemy);
}

}  // namespace

TEST_CASE("first-person arena headless: a fast bullet does not tunnel through a thin wall",
          "[runtime][codegen-entt][first-person-arena][projectile]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);
    const auto enemy = isolate_single_enemy(registry);
    const auto bullet = fire_one_bullet(registry);

    place_wall(registry, Vector3{.x = 0.0F, .y = kSkyY, .z = 3.0F}, Vector3{.x = 2.0F, .y = 2.0F, .z = 0.05F});
    registry.patch<WorldTransform>(enemy, [&](auto& written) { written.position = Vector3{.x = 0.0F, .y = kSkyY, .z = 4.5F}; });
    // One tick moves the bullet 1.5 m, from in front of the wall to past it.
    aim(registry, bullet, Vector3{.x = 0.0F, .y = kSkyY, .z = 2.5F}, Vector3{.x = 0.0F, .y = 0.0F, .z = 90.0F});
    cactus_headless_test::drive_frame(registry, kFrameDt);

    CHECK_FALSE(registry.valid(bullet));
    drive_frames(registry, 2);
    CHECK_FALSE(is_dying(registry, enemy));
}

TEST_CASE("first-person arena headless: the nearer wall stops a bullet before a farther enemy",
          "[runtime][codegen-entt][first-person-arena][projectile]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);
    const auto enemy = isolate_single_enemy(registry);
    const auto bullet = fire_one_bullet(registry);

    place_wall(registry, Vector3{.x = 0.0F, .y = kSkyY, .z = 3.0F}, Vector3{.x = 2.0F, .y = 2.0F, .z = 0.2F});
    registry.patch<WorldTransform>(enemy, [&](auto& written) { written.position = Vector3{.x = 0.0F, .y = kSkyY, .z = 3.7F}; });
    // Both lie inside this tick's 1.5 m of motion; the wall comes first.
    aim(registry, bullet, Vector3{.x = 0.0F, .y = kSkyY, .z = 2.5F}, Vector3{.x = 0.0F, .y = 0.0F, .z = 90.0F});
    cactus_headless_test::drive_frame(registry, kFrameDt);

    CHECK_FALSE(registry.valid(bullet));
    drive_frames(registry, 2);
    CHECK_FALSE(is_dying(registry, enemy));
}

TEST_CASE("first-person arena headless: a bullet sweeping through an enemy hits it",
          "[runtime][codegen-entt][first-person-arena][projectile]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);
    const auto enemy = isolate_single_enemy(registry);
    const auto bullet = fire_one_bullet(registry);

    registry.patch<WorldTransform>(enemy, [&](auto& written) { written.position = Vector3{.x = 0.0F, .y = kSkyY, .z = 3.0F}; });
    // The whole enemy lies between two tick positions of the bullet.
    aim(registry, bullet, Vector3{.x = 0.0F, .y = kSkyY, .z = 2.0F}, Vector3{.x = 0.0F, .y = 0.0F, .z = 120.0F});
    cactus_headless_test::drive_frame(registry, kFrameDt);

    CHECK_FALSE(registry.valid(bullet));
    CHECK(is_dying(registry, enemy));
}

TEST_CASE("first-person arena headless: bullets fly through the player and dying enemies",
          "[runtime][codegen-entt][first-person-arena][projectile]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);
    const auto enemy = isolate_single_enemy(registry);
    const auto player = only_entity<cactus_gen::main::Player>(registry);

    // Kill the enemy with a first bullet.
    const auto first = fire_one_bullet(registry);
    registry.patch<WorldTransform>(enemy, [&](auto& written) { written.position = Vector3{.x = 0.0F, .y = kSkyY, .z = 3.0F}; });
    aim(registry, first, Vector3{.x = 0.0F, .y = kSkyY, .z = 2.0F}, Vector3{.x = 0.0F, .y = 0.0F, .z = 60.0F});
    cactus_headless_test::drive_frame(registry, kFrameDt);
    REQUIRE(is_dying(registry, enemy));

    drive_frames(registry, 12);
    const auto second = fire_one_bullet(registry);
    registry.patch<WorldTransform>(enemy, [&](auto& written) { written.position = Vector3{.x = 0.0F, .y = kSkyY, .z = 3.0F}; });
    registry.patch<WorldTransform>(player, [&](auto& written) { written.position = Vector3{.x = 0.0F, .y = kSkyY, .z = 5.0F}; });
    aim(registry, second, Vector3{.x = 0.0F, .y = kSkyY, .z = 2.0F}, Vector3{.x = 0.0F, .y = 0.0F, .z = 240.0F});
    cactus_headless_test::drive_frame(registry, kFrameDt);

    // 4 m of motion crossed both the dying enemy and the player.
    REQUIRE(registry.valid(second));
    CHECK(registry.get<WorldTransform>(second).position.z == Catch::Approx(6.0F).margin(0.01F));
}

TEST_CASE("first-person arena headless: a bullet that hits nothing expires after its lifetime",
          "[runtime][codegen-entt][first-person-arena][projectile]") {
    cactus_raylib_fake::reset();
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, kFrameDt);
    const auto bullet = fire_one_bullet(registry);
    aim(registry, bullet, Vector3{.x = 0.0F, .y = kSkyY, .z = 0.0F}, Vector3{.x = 0.0F, .y = 20.0F, .z = 0.0F});

    drive_frames(registry, 100);
    REQUIRE(registry.valid(bullet));
    CHECK(registry.get<WorldTransform>(bullet).position.y > kSkyY + 30.0F);
    drive_frames(registry, 30);
    CHECK_FALSE(registry.valid(bullet));
}
