#include "backends/cpp-entt/runtime_internal.hpp"

#include "backends/cpp-entt/raylib_io.hpp"

#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>

#include <algorithm>
#include <exception>
#include <memory_resource>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace cactus::runtime::entt_backend {

namespace {

struct MeshResourceEntry {
    Mesh mesh{};
    // Declared asset path/id, filled on first submission (mirrors
    // ModelResourceEntry::path) so the lazy-load in ensure_mesh_resource can
    // select placeholder geometry by keyword match.
    std::string path;
    bool loaded{false};
    bool owned{false};
};

struct MaterialResourceEntry {
    Material material{};
    bool loaded{false};
    bool owned{false};
    Color diffuse_color{WHITE};
    bool diffuse_color_set{false};
};

std::pmr::vector<MeshSubmission>& mesh_queue() noexcept {
    static std::pmr::vector<MeshSubmission> queue{&render_queue_resource()};
    return queue;
}

std::unordered_map<int, MeshResourceEntry>& meshes() noexcept try {
    static std::unordered_map<int, MeshResourceEntry> entries;
    return entries;
} catch (...) {
    std::terminate();
}

std::unordered_map<int, MaterialResourceEntry>& materials() noexcept try {
    static std::unordered_map<int, MaterialResourceEntry> entries;
    return entries;
} catch (...) {
    std::terminate();
}

// Fixed tessellation for placeholder sphere geometry (design.md risk
// mitigation: a shared default for every sphere-shaped mesh asset, not
// per-entity-tunable, matching GenMeshCube's fixed 1x1x1 unit size).
// Only used by the real (non-fake) GenMeshSphere call below; the
// CACTUS_RAYLIB_FAKE headless build never reaches it.
#ifndef CACTUS_RAYLIB_FAKE
constexpr int kPlaceholderSphereRings  = 16;
constexpr int kPlaceholderSphereSlices = 16;
#endif

Color placeholder_material_color(const std::string_view asset_id) noexcept {
    if (asset_id.contains("ground")) {
        return Color{.r = 76, .g = 154, .b = 74, .a = 255};
    }
    if (asset_id.contains("bomb") || asset_id.contains("orange")) {
        return Color{.r = 255, .g = 149, .b = 32, .a = 255};
    }
    if (asset_id.contains("trunk") || asset_id.contains("brown")) {
        return Color{.r = 129, .g = 82, .b = 45, .a = 255};
    }
    if (asset_id.contains("crown") || asset_id.contains("green")) {
        return Color{.r = 50, .g = 180, .b = 75, .a = 255};
    }
    if (asset_id.contains("player") || asset_id.contains("blue")) {
        return Color{.r = 66, .g = 139, .b = 255, .a = 255};
    }
    return WHITE;
}

void clear_mesh_store() noexcept {
    for (auto& [runtime_id, entry] : meshes()) {
        (void)runtime_id;
        if (entry.loaded && entry.owned && cactus::runtime::raylib::IsWindowReady()) {
            UnloadMesh(entry.mesh);
        }
    }
    meshes().clear();
}

void clear_material_store() noexcept {
    for (auto& [runtime_id, entry] : materials()) {
        (void)runtime_id;
        if (entry.loaded && entry.owned && cactus::runtime::raylib::IsWindowReady()) {
            // The lit shader is shared; clear_lighting_shader frees it once.
            entry.material.shader = Shader{.id = rlGetShaderIdDefault(), .locs = rlGetShaderLocsDefault()};
            UnloadMaterial(entry.material);
        }
    }
    materials().clear();
}

Mesh* ensure_mesh_resource(const int runtime_id) {
    if (runtime_id < 0) {
        return nullptr;
    }
    auto& entry = meshes()[runtime_id];
    if (!entry.loaded) {
        if (!cactus::runtime::raylib::IsWindowReady()) {
            return nullptr;
        }
#ifdef CACTUS_RAYLIB_FAKE
        // UploadMesh needs a real GL context to create VBOs; headless
        // behavioral tests never create one. The fake's DrawMesh only
        // records its Mesh argument by value (never dereferences its data
        // pointers), so a zeroed placeholder is sufficient once the window
        // is (fake-)ready.
        entry.mesh = Mesh{};
#else
        // Both generators upload to the GPU internally; no separate
        // UploadMesh call is needed (or safe to skip re-triggering) here.
        entry.mesh = placeholder_mesh_shape(entry.path) == MeshPlaceholderShape::Sphere
                         ? GenMeshSphere(1.0F, kPlaceholderSphereRings, kPlaceholderSphereSlices)
                         : GenMeshCube(1.0F, 1.0F, 1.0F);
#endif
        entry.loaded = true;
        entry.owned  = true;
    }
    return &entry.mesh;
}

Material* ensure_material_resource(const int runtime_id) {
    if (runtime_id < 0) {
        return nullptr;
    }
    auto& entry = materials()[runtime_id];
    if (!entry.loaded) {
        if (!cactus::runtime::raylib::IsWindowReady()) {
            return nullptr;
        }
        entry.material = LoadMaterialDefault();
        entry.loaded   = true;
        entry.owned    = true;
    }
    if (Shader* shader = ensure_lighting_shader(); shader != nullptr) {
        entry.material.shader = *shader;
    }
    return &entry.material;
}

void flush_mesh_queue() noexcept try {
    if (mesh_queue().empty()) {
        return;
    }

    render_debug_state_storage().used_default_3d_camera = true;
    (void)note_frame_lights();
    if (!cactus::runtime::raylib::IsWindowReady()) {
        return;
    }

    const Camera3D camera = get_active_camera_3d();

    apply_lights(camera);

    begin_mode_3d(camera);
    for (const auto& submission : mesh_queue()) {
        Mesh* mesh         = ensure_mesh_resource(submission.mesh_runtime_id);
        Material* material = ensure_material_resource(submission.material_runtime_id);
        if (mesh == nullptr || material == nullptr) {
            continue;
        }
        material->maps[MATERIAL_MAP_DIFFUSE].color = submission.diffuse_color;
        cactus::runtime::raylib::DrawMesh(*mesh, *material, mesh_transform_matrix(submission));
    }
    end_mode_3d();
} catch (...) {
    std::terminate();
}

}  // namespace

MeshPlaceholderShape placeholder_mesh_shape(const std::string_view asset_id) noexcept {
    if (asset_id.contains("sphere")) {
        return MeshPlaceholderShape::Sphere;
    }
    return MeshPlaceholderShape::Cube;
}

void submit_mesh(const Vector3 position,
                 const Quat rotation,
                 const Vector3 scale,
                 const AssetHandle mesh,
                 const AssetHandle material,
                 const bool visible,
                 const bool /*cast_shadow*/,
                 const CactusColor tint) noexcept try {
    if (!visible) {
        return;
    }
    const auto mesh_resolved     = shared_asset_registry().resolve(AssetKind::Mesh, mesh);
    const auto material_resolved = shared_asset_registry().resolve(AssetKind::Material, material);
    if (!mesh_resolved.ready() || !material_resolved.ready()) {
        note_missing_asset();
        return;
    }
    auto& mesh_entry = meshes()[mesh_resolved.runtime_id];
    if (mesh_entry.path.empty()) {
        mesh_entry.path = std::string{mesh_resolved.asset_id};
    }
    auto& mat_entry = materials()[material_resolved.runtime_id];
    if (!mat_entry.diffuse_color_set) {
        mat_entry.diffuse_color     = placeholder_material_color(material_resolved.asset_id);
        mat_entry.diffuse_color_set = true;
    }
    // Renderer.color is a per-entity multiplicative tint on the shared
    // material's resolved placeholder color (design.md: mirrors
    // BillboardRenderer.color's existing "#FFFFFFFF = no tint" contract), so
    // it's applied here per-submission rather than cached on mat_entry.
    const Color resolved_color = tinted_material_color(mat_entry.diffuse_color, tint);
    mesh_queue().push_back(MeshSubmission{
        .position            = position,
        .rotation            = rotation,
        .scale               = scale,
        .mesh_runtime_id     = mesh_resolved.runtime_id,
        .material_runtime_id = material_resolved.runtime_id,
        .diffuse_color       = resolved_color,
    });
    render_debug_state_storage().submitted_mesh_colors.push_back(resolved_color);
    ++render_debug_state_storage().submitted_meshes;
} catch (...) {
    std::terminate();
}

void begin_mesh_frame() noexcept {
    mesh_queue().clear();
}

void flush_meshes() noexcept {
    if (active_viewport_volume()) {
        flush_mesh_queue();
    }
    mesh_queue().clear();
}

void release_meshes() noexcept {
    mesh_queue().clear();
    clear_mesh_store();
    clear_material_store();
}

}  // namespace cactus::runtime::entt_backend
