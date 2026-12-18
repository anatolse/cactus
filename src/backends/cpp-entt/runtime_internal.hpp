#pragma once

// Shared between the flat runtime and the optional render service objects.
// Nothing here may name a service, so a flat program links none of them.

#include "backends/cpp-entt/runtime.hpp"

#include <raylib.h>
#include <raymath.h>

#include <array>
#include <cstdint>
#include <memory_resource>
#include <string>

namespace cactus::runtime::entt_backend {

struct MeshSubmission {
    Vector3 position{};
    Quat rotation{};
    Vector3 scale{};
    int mesh_runtime_id{-1};
    int material_runtime_id{-1};
    Color diffuse_color{WHITE};
};

struct TextureResourceEntry {
    Texture2D texture{};
    bool loaded{false};
    bool owned{false};
    // Read from disk once: the decoded image waits here for GPU upload, and
    // its size answers UI measurement without a graphics context.
    bool probed{false};
    Image image{};
    int width{0};
    int height{0};
    bool fallback{false};  // the file was missing or unreadable
};

constexpr int kMaxMeshLights        = 4;
constexpr int kPointLightType       = 1;
constexpr int kDirectionalLightType = 2;

struct LightingShaderState {
    Shader shader{};
    bool loaded{false};
    int ambient_loc{-1};
    int view_pos_loc{-1};
    int triplanar_loc{-1};
    int flipbook_loc{-1};
    std::array<int, kMaxMeshLights> enabled_locs{};
    std::array<int, kMaxMeshLights> type_locs{};
    std::array<int, kMaxMeshLights> position_locs{};
    std::array<int, kMaxMeshLights> target_locs{};
    std::array<int, kMaxMeshLights> color_locs{};
};

// A point or directional light resolved into the single shared shape the
// shader's `position` uniform slot expects: for point
// lights this is the light's world position; for directional lights it is a
// pre-normalized surface-to-light unit vector, reusing the slot instead of
// adding a dedicated direction uniform.
struct ResolvedLight {
    int type{kPointLightType};
    Vector3 position{};
    CactusColor color{};
};

struct LightBudget {
    int point_count{0};
    int directional_count{0};
    int active_lights{0};
};

struct FrameLights {
    LightBudget budget;
    std::array<ResolvedLight, kMaxMeshLights> resolved{};
};

// A material's 8-bit diffuse color times a tint, converted once.
[[nodiscard]] inline Color tinted_material_color(const Color material, const CactusColor tint) noexcept {
    return to_raylib_color(color_from_raylib(material) * tint);
}

[[nodiscard]] inline Matrix mesh_transform_matrix(const MeshSubmission& submission) noexcept {
    const Matrix scale       = MatrixScale(submission.scale.x, submission.scale.y, submission.scale.z);
    const Matrix rotation    = QuaternionToMatrix(submission.rotation);
    const Matrix translation = MatrixTranslate(submission.position.x, submission.position.y, submission.position.z);
    return MatrixMultiply(MatrixMultiply(scale, rotation), translation);
}

[[nodiscard]] RenderDebugState& render_debug_state_storage() noexcept;
[[nodiscard]] std::pmr::unsynchronized_pool_resource& render_queue_resource() noexcept;
void note_missing_asset() noexcept;
[[nodiscard]] std::string resolve_asset_path(const std::string& registered_path);
[[nodiscard]] TextureResourceEntry& probe_texture(int runtime_id);
[[nodiscard]] Texture2D* ensure_texture_resource(int runtime_id);
[[nodiscard]] std::uint64_t& render_frame_counter() noexcept;
[[nodiscard]] bool active_viewport_volume() noexcept;
// Draws into the active surface again after a texture bake switched to another target.
void resume_viewport_target() noexcept;
// Draws and clears the viewport's queued 2D text.
void flush_flat_viewport() noexcept;

[[nodiscard]] LightingShaderState& lighting_shader_state() noexcept;
[[nodiscard]] Shader* ensure_lighting_shader();
[[nodiscard]] Shader* ensure_skinned_lighting_shader();
[[nodiscard]] FrameLights note_frame_lights();
void apply_lights(const Camera3D& camera);

}  // namespace cactus::runtime::entt_backend
