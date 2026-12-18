#include "backends/cpp-entt/runtime_internal.hpp"

#include "backends/cpp-entt/raylib_io.hpp"

#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace cactus::runtime::entt_backend {

namespace {

struct TextSubmission3D {
    uint32_t entity_id{0};
    Vector3 position{};
    Quat rotation{};
    Vector3 scale{};
    int font_size{1};
    CactusColor color{};
    std::string text;
};

struct TextLabel3DEntry {
    RenderTexture2D rt{};
    std::string cached_text;
    int cached_font_size{0};
    CactusColor cached_color{};
    bool loaded{false};
};

std::vector<TextSubmission3D>& text_3d_queue() noexcept {
    static std::vector<TextSubmission3D> queue;
    return queue;
}

std::unordered_map<uint32_t, TextLabel3DEntry>& text_label_3d_cache() noexcept try {
    static std::unordered_map<uint32_t, TextLabel3DEntry> cache;
    return cache;
} catch (...) {
    std::terminate();
}

// Shared 1×1 XY-plane mesh (normal = +Z). V coordinates are pre-flipped to
// cancel the RenderTexture2D vertical inversion so text appears upright.
Mesh& text_plane_mesh() noexcept {
    static Mesh mesh{};
    static bool ready{false};
    if (!ready && cactus::runtime::raylib::IsWindowReady()) {
        constexpr int kVerts     = 4;
        constexpr int kTriangles = 2;

        mesh.vertexCount   = kVerts;
        mesh.triangleCount = kTriangles;

        mesh.vertices  = static_cast<float*>(MemAlloc(static_cast<unsigned>(kVerts * 3) * sizeof(float)));
        mesh.texcoords = static_cast<float*>(MemAlloc(static_cast<unsigned>(kVerts * 2) * sizeof(float)));
        mesh.normals   = static_cast<float*>(MemAlloc(static_cast<unsigned>(kVerts * 3) * sizeof(float)));
        mesh.indices =
            static_cast<unsigned short*>(MemAlloc(static_cast<unsigned>(kTriangles * 3) * sizeof(unsigned short)));

        // Positions: XY plane, centred, counter-clockwise when viewed from +Z
        // [0] bottom-left  [1] bottom-right  [2] top-right  [3] top-left
        const std::array<float, 12> verts = {
            -0.5F,
            -0.5F,
            0.0F,
            0.5F,
            -0.5F,
            0.0F,
            0.5F,
            0.5F,
            0.0F,
            -0.5F,
            0.5F,
            0.0F,
        };
        // UVs: V=0 at top, V=1 at bottom — cancels RenderTexture2D Y-flip
        const std::array<float, 8> uvs = {
            0.0F,
            1.0F,
            1.0F,
            1.0F,
            1.0F,
            0.0F,
            0.0F,
            0.0F,
        };
        const std::array<float, 12> normals = {
            0.0F,
            0.0F,
            1.0F,
            0.0F,
            0.0F,
            1.0F,
            0.0F,
            0.0F,
            1.0F,
            0.0F,
            0.0F,
            1.0F,
        };
        const std::array<unsigned short, 6> indices = {0, 1, 2, 0, 2, 3};

        for (int i = 0; i < kVerts * 3; ++i) {
            mesh.vertices[i] = verts[static_cast<size_t>(i)];
        }
        for (int i = 0; i < kVerts * 2; ++i) {
            mesh.texcoords[i] = uvs[static_cast<size_t>(i)];
        }
        for (int i = 0; i < kVerts * 3; ++i) {
            mesh.normals[i] = normals[static_cast<size_t>(i)];
        }
        for (int i = 0; i < kTriangles * 3; ++i) {
            mesh.indices[i] = indices[static_cast<size_t>(i)];
        }

        UploadMesh(&mesh, false);
        ready = true;
    }
    return mesh;
}

void flush_text_3d_queue() noexcept try {
    if (text_3d_queue().empty() || !cactus::runtime::raylib::IsWindowReady()) {
        return;
    }

    constexpr int kPixelsPerWorldUnit = 256;

    // Phase 1: bake dirty render textures (must be outside any BeginMode block)
    for (auto& sub : text_3d_queue()) {
        if (sub.text.empty()) {
            continue;
        }
        auto& entry      = text_label_3d_cache()[sub.entity_id];
        const bool dirty = !entry.loaded || entry.cached_text != sub.text || entry.cached_font_size != sub.font_size ||
                           entry.cached_color.r != sub.color.r || entry.cached_color.g != sub.color.g ||
                           entry.cached_color.b != sub.color.b || entry.cached_color.a != sub.color.a;
        if (!dirty) {
            continue;
        }
        const int tex_h = std::max(64, sub.font_size * kPixelsPerWorldUnit);
        const int tex_w = tex_h * 4;
        if (entry.loaded) {
            UnloadRenderTexture(entry.rt);
        }
        entry.rt     = LoadRenderTexture(tex_w, tex_h);
        entry.loaded = true;

        const int bake_fs   = static_cast<int>(static_cast<float>(tex_h) * 0.75F);
        const int text_w_px = MeasureText(sub.text.c_str(), bake_fs);
        const int draw_x    = (tex_w - text_w_px) / 2;
        const int draw_y    = (tex_h - bake_fs) / 2;

        cactus::runtime::raylib::BeginTextureMode(entry.rt);
        cactus::runtime::raylib::ClearBackground(CactusColor{});
        cactus::runtime::raylib::DrawText(sub.text.c_str(), draw_x, draw_y, bake_fs, sub.color);
        cactus::runtime::raylib::EndTextureMode();
        resume_viewport_target();

        entry.cached_text      = sub.text;
        entry.cached_font_size = sub.font_size;
        entry.cached_color     = sub.color;
    }

    // Phase 2: draw plane meshes inside the 3D camera block
    const Camera3D camera = get_active_camera_3d();

    Mesh& plane = text_plane_mesh();

    Material mat = LoadMaterialDefault();
    begin_mode_3d(camera);
    for (const auto& sub : text_3d_queue()) {
        if (sub.text.empty()) {
            continue;
        }
        auto it = text_label_3d_cache().find(sub.entity_id);
        if (it == text_label_3d_cache().end() || !it->second.loaded) {
            continue;
        }
        mat.maps[MATERIAL_MAP_DIFFUSE].texture = it->second.rt.texture;

        const Matrix xform = mesh_transform_matrix(MeshSubmission{
            .position = sub.position,
            .rotation = sub.rotation,
            .scale    = sub.scale,
        });
        cactus::runtime::raylib::DrawMesh(plane, mat, xform);
        mat.maps[MATERIAL_MAP_DIFFUSE].texture = Texture2D{};
    }
    end_mode_3d();
    UnloadMaterial(mat);
} catch (...) {
    std::terminate();
}

}  // namespace

void submit_text_3d(const uint32_t entity_id,
                    const Vector3 position,
                    const Quat rotation,
                    const Vector3 scale,
                    const int font_size,
                    const CactusColor color,
                    const std::string& text,
                    const bool visible) noexcept try {
    if (!visible) {
        return;
    }
    auto& debug = render_debug_state_storage();
    ++debug.submitted_texts_3d;
    debug.submitted_text_3d_positions.push_back(position);
    debug.submitted_text_3d_colors.push_back(color);
    text_3d_queue().push_back(TextSubmission3D{
        .entity_id = entity_id,
        .position  = position,
        .rotation  = rotation,
        .scale     = scale,
        .font_size = font_size,
        .color     = color,
        .text      = text,
    });
} catch (...) {
    std::terminate();
}

void begin_text_3d_frame() noexcept {
    text_3d_queue().clear();
}

void flush_text_3d() noexcept {
    if (active_viewport_volume()) {
        flush_text_3d_queue();
    }
    text_3d_queue().clear();
}

void release_text_3d() noexcept {
    text_3d_queue().clear();
    if (cactus::runtime::raylib::IsWindowReady()) {
        for (auto& [id, entry] : text_label_3d_cache()) {
            if (entry.loaded) {
                UnloadRenderTexture(entry.rt);
            }
        }
    }
    text_label_3d_cache().clear();
}

}  // namespace cactus::runtime::entt_backend
