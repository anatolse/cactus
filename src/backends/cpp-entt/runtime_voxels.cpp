#include "backends/cpp-entt/runtime_internal.hpp"

#include "backends/cpp-entt/raylib_io.hpp"

#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <optional>
#include <ranges>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace cactus::runtime::entt_backend {

namespace {

// ── Voxel volumes ────────────────────────────────────────────────────────────
// One cache per Volume entity: its surface grid and, per chunk, one mesh per
// texture, kept until the chunk changes. A cutaway view keeps a second mesh set
// for the chunks its ceiling crosses.

struct VoxelChunkMesh {
    std::uint32_t texture = 0;
    Mesh mesh{};
    int faces = 0;
};

struct VoxelChunkCache {
    bool built = false;
    std::optional<int> ceiling;
    std::vector<VoxelChunkMesh> meshes;
};

struct VoxelVolumeRender {
    VoxelSurfaceGrid grid;
    std::uint64_t synced_frame = 0;
    std::vector<VoxelChunkCache> full;
    std::vector<VoxelChunkCache> cut;
};

struct VoxelSubmission {
    entt::entity volume{entt::null};
    std::optional<int> ceiling;
};

std::unordered_map<entt::entity, VoxelVolumeRender>& voxel_volumes() noexcept try {
    static std::unordered_map<entt::entity, VoxelVolumeRender> volumes;
    return volumes;
} catch (...) {
    std::terminate();
}

std::vector<VoxelSubmission>& voxel_queue() noexcept try {
    static std::vector<VoxelSubmission> queue;
    return queue;
} catch (...) {
    std::terminate();
}

std::unordered_map<std::uint32_t, Material>& voxel_materials() noexcept try {
    static std::unordered_map<std::uint32_t, Material> materials;
    return materials;
} catch (...) {
    std::terminate();
}

std::uint64_t& voxel_world() noexcept {
    static std::uint64_t world = 0;
    return world;
}

Mesh upload_voxel_mesh(const VoxelMeshData& data) {
    Mesh mesh{};
    mesh.vertexCount   = static_cast<int>(data.positions.size() / 3);
    mesh.triangleCount = mesh.vertexCount / 3;
    const auto copy    = [](const std::vector<float>& values) {
        auto* target = static_cast<float*>(MemAlloc(static_cast<unsigned int>(values.size() * sizeof(float))));
        std::ranges::copy(values, target);
        return target;
    };
    mesh.vertices  = copy(data.positions);
    mesh.normals   = copy(data.normals);
    mesh.texcoords = copy(data.texcoords);
#ifndef CACTUS_RAYLIB_FAKE
    UploadMesh(&mesh, false);
#endif
    return mesh;
}

void release_voxel_meshes(VoxelChunkCache& cache) noexcept {
    for (auto& chunk_mesh : cache.meshes) {
#ifdef CACTUS_RAYLIB_FAKE
        MemFree(chunk_mesh.mesh.vertices);
        MemFree(chunk_mesh.mesh.normals);
        MemFree(chunk_mesh.mesh.texcoords);
#else
        UnloadMesh(chunk_mesh.mesh);
#endif
    }
    cache.meshes.clear();
    cache.built = false;
}

void release_voxel_volume(VoxelVolumeRender& volume) noexcept {
    for (auto& cache : volume.full) {
        release_voxel_meshes(cache);
    }
    for (auto& cache : volume.cut) {
        release_voxel_meshes(cache);
    }
}

void clear_voxel_store() noexcept {
    for (auto& [entity, volume] : voxel_volumes()) {
        (void)entity;
        release_voxel_volume(volume);
    }
    voxel_volumes().clear();
    voxel_queue().clear();
    // The maps belong to these materials; their textures and shader are shared.
    for (auto& [texture, material] : voxel_materials()) {
        (void)texture;
        MemFree(material.maps);
    }
    voxel_materials().clear();
}

void build_voxel_chunk(const VoxelSurfaceGrid& grid, int chunk, std::optional<int> ceiling, VoxelChunkCache& cache) {
    release_voxel_meshes(cache);
    for (const auto& part : build_voxel_chunk_meshes(grid, chunk, ceiling)) {
        cache.meshes.push_back(
            VoxelChunkMesh{.texture = part.texture, .mesh = upload_voxel_mesh(part.mesh), .faces = part.faces});
    }
    cache.built   = true;
    cache.ceiling = ceiling;
    ++render_debug_state_storage().voxel_chunk_builds;
}

// In a check build: a kept chunk draws what a rebuilt one would.
void check_voxel_chunk(const VoxelSurfaceGrid& grid, int chunk, const VoxelChunkCache& cache) {
    const auto rebuilt = build_voxel_chunk_meshes(grid, chunk, cache.ceiling);
    const auto same    = std::ranges::equal(rebuilt, cache.meshes, {}, [](const VoxelTextureMesh& part) {
        return std::pair{part.texture, part.faces};
    }, [](const VoxelChunkMesh& mesh) { return std::pair{mesh.texture, mesh.faces}; });
    if (!same) {
        fail_incremental_check("voxel surface", "chunk " + std::to_string(chunk) + " differs from a rebuilt one");
    }
}

Material& voxel_material(std::uint32_t texture) {
    auto [found, created] = voxel_materials().try_emplace(texture);
    Material& material    = found->second;
    if (created) {
        material = LoadMaterialDefault();
        const auto resolved = shared_asset_registry().resolve(AssetKind::Texture, texture);
        if (resolved.ready()) {
            if (const Texture2D* image = ensure_texture_resource(resolved.runtime_id); image != nullptr) {
                material.maps[MATERIAL_MAP_DIFFUSE].texture = *image;
            }
        }
        material.maps[MATERIAL_MAP_DIFFUSE].color = WHITE;
    }
    if (Shader* shader = ensure_lighting_shader(); shader != nullptr) {
        material.shader = *shader;
    }
    return material;
}

struct FlipbookPlay {
    entt::entity owner{entt::null};
    float fps  = 0.0F;
    int frames = 1;
};

// This frame's flipbooks by texture handle.
std::unordered_map<AssetHandle, FlipbookPlay>& flipbooks() {
    static std::unordered_map<AssetHandle, FlipbookPlay> value;
    return value;
}

// Textures whose flipbook was already diagnosed.
std::unordered_set<AssetHandle>& diagnosed_flipbooks() {
    static std::unordered_set<AssetHandle> value;
    return value;
}

void diagnose_flipbook(AssetHandle texture, const std::string& message) {
    if (diagnosed_flipbooks().insert(texture).second) {
        render_debug_state_storage().texture_diagnostics.push_back(message);
    }
}

// The (frame, frames) faces drawn with `texture` show now; (0, 1) for a still texture.
std::pair<int, int> voxel_texture_frame(AssetHandle texture) {
    const auto found = flipbooks().find(texture);
    if (found == flipbooks().end()) {
        return {0, 1};
    }
    const auto& play = found->second;
    return {flipbook_frame(cactus::runtime::raylib::GetTime(), play.fps, play.frames), play.frames};
}

void set_voxel_flipbook(std::pair<int, int> frame) noexcept {
    const auto& state = lighting_shader_state();
    if (!state.loaded || state.flipbook_loc < 0) {
        return;
    }
    const std::array<float, 2> value{static_cast<float>(frame.first), static_cast<float>(frame.second)};
    SetShaderValue(state.shader, state.flipbook_loc, value.data(), SHADER_UNIFORM_VEC2);
}

// Smooth surfaces take their texture from world position; null turns it off.
void set_voxel_triplanar(const VoxelVolumeDesc* desc) noexcept {
    const auto& state = lighting_shader_state();
    if (!state.loaded || state.triplanar_loc < 0) {
        return;
    }
    std::array<float, 4> value{};
    if (desc != nullptr && desc->surface.smooth) {
        value = {desc->origin.x, desc->origin.y, desc->origin.z, 1.0F / desc->cell_size};
    }
    SetShaderValue(state.shader, state.triplanar_loc, value.data(), SHADER_UNIFORM_VEC4);
}

void draw_voxel_volume(VoxelVolumeRender& volume, std::optional<int> ceiling) {
    auto& debug = render_debug_state_storage();
    set_voxel_triplanar(&volume.grid.desc());
    for (int chunk = 0; chunk < volume.grid.chunk_count(); ++chunk) {
        const auto view = volume.grid.chunk_view(chunk, ceiling);
        if (view == VoxelChunkView::Hidden) {
            continue;
        }
        const bool cut          = view == VoxelChunkView::Cut;
        auto& cache             = cut ? volume.cut[static_cast<std::size_t>(chunk)]
                                      : volume.full[static_cast<std::size_t>(chunk)];
        const auto wanted       = cut ? ceiling : std::nullopt;
        if (!cache.built || cache.ceiling != wanted) {
            build_voxel_chunk(volume.grid, chunk, wanted, cache);
        } else if (incremental_check_active()) {
            check_voxel_chunk(volume.grid, chunk, cache);
        }
        for (const auto& chunk_mesh : cache.meshes) {
            const auto frame = voxel_texture_frame(chunk_mesh.texture);
            set_voxel_flipbook(frame);
            cactus::runtime::raylib::DrawMesh(chunk_mesh.mesh, voxel_material(chunk_mesh.texture), MatrixIdentity());
            ++debug.voxel_draw_calls;
            debug.voxel_faces_drawn += chunk_mesh.faces;
            debug.voxel_draw_frames.push_back(frame);
        }
    }
}

void flush_voxel_queue() noexcept try {
    if (voxel_queue().empty() || !cactus::runtime::raylib::IsWindowReady()) {
        voxel_queue().clear();
        return;
    }
    render_debug_state_storage().used_default_3d_camera = true;
    const Camera3D camera                                = get_active_camera_3d();
    apply_lights(camera);
    begin_mode_3d(camera);
    for (const auto& submission : voxel_queue()) {
        const auto found = voxel_volumes().find(submission.volume);
        if (found != voxel_volumes().end()) {
            draw_voxel_volume(found->second, submission.ceiling);
        }
    }
    set_voxel_triplanar(nullptr);
    set_voxel_flipbook({0, 1});
    end_mode_3d();
    voxel_queue().clear();
} catch (...) {
    std::terminate();
}

}  // namespace

std::optional<int> flipbook_frame_count(int width, int height) noexcept {
    if (width <= 0 || height <= 0 || height % width != 0) {
        return std::nullopt;
    }
    return height / width;
}

int flipbook_frame(double seconds, float fps, int frames) noexcept {
    if (frames <= 1 || fps <= 0.0F || !(seconds >= 0.0)) {
        return 0;
    }
    const auto shown = static_cast<std::int64_t>(std::floor(seconds * static_cast<double>(fps)));
    return static_cast<int>(shown % frames);
}

void submit_texture_flipbook(entt::entity owner, AssetHandle texture, float fps) noexcept try {
    const auto resolved = shared_asset_registry().resolve(AssetKind::Texture, texture);
    if (!resolved.ready()) {
        note_missing_asset();
        return;
    }
    const auto path            = shared_asset_registry().asset_id_for_runtime(AssetKind::Texture, resolved.runtime_id);
    const auto [found, joined] = flipbooks().try_emplace(texture, FlipbookPlay{.owner = owner, .fps = fps});
    if (!joined && found->second.owner != owner) {
        diagnose_flipbook(texture, "two flipbooks play texture " + path);
        return;
    }
    const auto& image  = probe_texture(resolved.runtime_id);
    const auto frames  = flipbook_frame_count(image.width, image.height);
    if (!frames.has_value()) {
        diagnose_flipbook(texture, "flipbook texture is not a vertical strip of square frames: " + path);
        flipbooks().erase(found);
        return;
    }
    found->second.fps    = fps;
    found->second.frames = *frames;
} catch (...) {
    std::terminate();
}

VoxelSurfaceGrid* voxel_volume_begin(std::uint64_t world, entt::entity volume, const VoxelVolumeDesc& desc) noexcept try {
    if (voxel_world() != world) {
        clear_voxel_store();
        voxel_world() = world;
    }
    auto& render = voxel_volumes()[volume];
    if (render.synced_frame == render_frame_counter()) {
        return nullptr;
    }
    render.synced_frame = render_frame_counter();
    render.grid.begin(desc);
    return &render.grid;
} catch (...) {
    std::terminate();
}

void voxel_volume_end(entt::entity volume) noexcept try {
    auto& render = voxel_volumes()[volume];
    render.grid.end();
    const auto chunks = static_cast<std::size_t>(render.grid.chunk_count());
    if (render.full.size() != chunks) {
        release_voxel_volume(render);
        render.full.assign(chunks, VoxelChunkCache{});
        render.cut.assign(chunks, VoxelChunkCache{});
    }
    for (const int chunk : render.grid.take_dirty_chunks()) {
        render.full[static_cast<std::size_t>(chunk)].built = false;
        render.cut[static_cast<std::size_t>(chunk)].built  = false;
    }
} catch (...) {
    std::terminate();
}

void submit_voxel_volume(entt::entity volume, std::optional<int> ceiling) noexcept try {
    voxel_queue().push_back(VoxelSubmission{.volume = volume, .ceiling = ceiling});
} catch (...) {
    std::terminate();
}

void begin_voxel_frame() noexcept {
    flipbooks().clear();
    // A volume not drawn last frame was destroyed or replaced.
    std::erase_if(voxel_volumes(), [](auto& entry) {
        const bool stale = entry.second.synced_frame + 2 < render_frame_counter();
        if (stale) {
            release_voxel_volume(entry.second);
        }
        return stale;
    });
}

void flush_voxels() noexcept {
    if (active_viewport_volume()) {
        flush_voxel_queue();
    }
    voxel_queue().clear();
}

void release_voxels() noexcept {
    clear_voxel_store();
    flipbooks().clear();
    diagnosed_flipbooks().clear();
}

}  // namespace cactus::runtime::entt_backend
