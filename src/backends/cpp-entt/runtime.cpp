#include "backends/cpp-entt/runtime.hpp"

#include "backends/cpp-entt/raylib_io.hpp"

#include <raylib.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stop_token>
#include <thread>

#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#endif
#include <iostream>
#include <iterator>
#include <map>
#include <array>
#include <cmath>
#include <cstring>
#include <exception>
#include <filesystem>
#include <format>
#include <limits>
#include <memory_resource>
#include <numbers>
#include <numeric>
#include <optional>
#include <ranges>
#include <raymath.h>
#include <rlgl.h>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace cactus::runtime::entt_backend {

namespace {

// A viewport surface's two pictures: rules read `front`, the viewport draws into the other.
struct SurfacePictures {
    std::array<RenderTexture2D, 2> pictures{};
    std::size_t front = 0;
    bool kept         = false;

    [[nodiscard]] RenderTexture2D& back() noexcept { return pictures[1 - front]; }
};

// What the active viewport draws into, a surface or the screen when null, and its rectangle on screen.
struct ViewportTarget {
    SurfacePictures* surface = nullptr;
    Rectangle rect{};
};

ViewportTarget& viewport_target_storage() noexcept {
    static ViewportTarget target{};
    return target;
}

}  // namespace

// Draws into the active surface again after a texture bake switched to another target.
static void resume_viewport_target() noexcept;
static void release_viewport_surfaces() noexcept;

namespace {
RenderDebugState& render_debug_state_storage() noexcept {
    static RenderDebugState state;
    return state;
}

Camera2D& active_camera_2d_storage() noexcept {
    static Camera2D cam{.offset = {}, .target = {}, .rotation = 0.0F, .zoom = 1.0F};
    return cam;
}

Camera3D& active_camera_3d_storage() noexcept {
    static Camera3D cam{.position   = {.x = 6.0F, .y = 6.0F, .z = 6.0F},
                        .target     = {.x = 0.0F, .y = 0.0F, .z = 0.0F},
                        .up         = {.x = 0.0F, .y = 1.0F, .z = 0.0F},
                        .fovy       = 45.0F,
                        .projection = CAMERA_PERSPECTIVE};
    return cam;
}

EditorHitTestImpl& hit_test_impl_storage() noexcept {
    static EditorHitTestImpl impl;
    return impl;
}

EditorSpawnImpl& spawn_impl_storage() noexcept {
    static EditorSpawnImpl impl;
    return impl;
}

EditorRaycastImpl& raycast_impl_storage() noexcept {
    static EditorRaycastImpl impl;
    return impl;
}

EditorActiveModeImpl& active_mode_impl_storage() noexcept {
    static EditorActiveModeImpl impl;
    return impl;
}

EditorIsActiveImpl& is_active_impl_storage() noexcept {
    static EditorIsActiveImpl impl;
    return impl;
}

PointerCandidatesImpl& pointer_window_candidates_impl_storage() noexcept {
    static PointerCandidatesImpl impl;
    return impl;
}

PointerCandidatesImpl& pointer_world_candidates_impl_storage() noexcept {
    static PointerCandidatesImpl impl;
    return impl;
}

entt::entity& pointer_hovered_entity_storage() noexcept {
    static entt::entity entity{entt::null};
    return entity;
}

entt::entity& pointer_captured_entity_storage() noexcept {
    static entt::entity entity{entt::null};
    return entity;
}

constexpr int kPointerPrimaryMouseButton = 0;  // raylib MOUSE_BUTTON_LEFT

struct SpriteSubmission {
    Vector2 position{};
    Vector2 size{};
    CactusColor color{};
    int runtime_id{-1};
    int layer{0};
};

struct MeshSubmission {
    Vector3 position{};
    Quat rotation{};
    Vector3 scale{};
    int mesh_runtime_id{-1};
    int material_runtime_id{-1};
    Color diffuse_color{WHITE};
};

struct ModelSubmission {
    Vector3 position{};
    Quat rotation{};
    Vector3 scale{};
    int model_runtime_id{-1};
    bool cast_shadow{true};
    CactusColor tint{color_from_bytes(255, 255, 255, 255)};
    // Animated submissions carry the entity's ModelAnimator pose; the flush
    // re-poses the shared model per submission (dsl-model-animation D1).
    int clip{0};
    float time{0.0F};
    bool animated{false};
};

struct PointLightSubmission {
    Vector3 position{};
    CactusColor color{};
    float range{10.0F};
};

struct DirectionalLightSubmission {
    Vector3 direction{};
    CactusColor color{};
};

struct TextSubmission2D {
    Vector2 position{};
    float rotation_deg{0.0F};
    Vector2 scale{.x = 1.0F, .y = 1.0F};
    int font_size{32};
    CactusColor color{};
    std::string text;
};

struct TextSubmission3D {
    uint32_t entity_id{0};
    Vector3 position{};
    Quat rotation{};
    Vector3 scale{};
    int font_size{1};
    CactusColor color{};
    std::string text;
};

// Window-space HUD text (dsl-model-animation D5): window-global, top-left
// origin pixels, flushed after all viewport rendering so labels overlay both
// 2D and 3D content in any WorldTransform flavor.
struct ScreenLabelSubmission {
    Vector2 position{};
    int font_size{32};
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

// Model assets materialize lazily (dsl-model-assets D3/D4): registration only
// stores the path; the GLB is loaded on first render-time use, and a failed
// load is recorded so it is never retried.
struct ModelResourceEntry {
    Model model{};
    std::string path;
    // Clip data loads lazily on first animated draw or introspection call and
    // is freed in clear_model_store (dsl-model-animation D4).
    ModelAnimation* animations{nullptr};
    int animation_count{0};
    bool animations_load_attempted{false};
    // Skeleton within the bone limit: materials bound to the skinned shader.
    bool skinned{false};
    bool loaded{false};
    bool failed{false};
};

std::pmr::unsynchronized_pool_resource& render_queue_resource() noexcept {
    static std::pmr::unsynchronized_pool_resource resource;
    return resource;
}

std::pmr::vector<SpriteSubmission>& sprite_queue() noexcept {
    static std::pmr::vector<SpriteSubmission> queue{&render_queue_resource()};
    return queue;
}

std::pmr::vector<MeshSubmission>& mesh_queue() noexcept {
    static std::pmr::vector<MeshSubmission> queue{&render_queue_resource()};
    return queue;
}

std::pmr::vector<ModelSubmission>& model_queue() noexcept {
    static std::pmr::vector<ModelSubmission> queue{&render_queue_resource()};
    return queue;
}

std::pmr::vector<PointLightSubmission>& point_light_queue() noexcept {
    static std::pmr::vector<PointLightSubmission> queue{&render_queue_resource()};
    return queue;
}

std::pmr::vector<DirectionalLightSubmission>& directional_light_queue() noexcept {
    static std::pmr::vector<DirectionalLightSubmission> queue{&render_queue_resource()};
    return queue;
}

std::vector<TextSubmission2D>& text_2d_queue() noexcept {
    static std::vector<TextSubmission2D> queue;
    return queue;
}

std::vector<TextSubmission3D>& text_3d_queue() noexcept {
    static std::vector<TextSubmission3D> queue;
    return queue;
}

// Window-space UI, drawn after every viewport so world content never covers
// it. Each active viewport's render pass repeats the same UI, so a frame keeps
// only the first viewport's primitives.
struct UiQueue {
    bool started{false};
    entt::entity viewport{entt::null};
    std::vector<UiPrimitive> primitives;
};

UiQueue& ui_queue() noexcept {
    static UiQueue queue;
    return queue;
}

std::vector<ScreenLabelSubmission>& screen_label_queue() noexcept {
    static std::vector<ScreenLabelSubmission> queue;
    return queue;
}

std::unordered_map<uint32_t, TextLabel3DEntry>& text_label_3d_cache() noexcept try {
    static std::unordered_map<uint32_t, TextLabel3DEntry> cache;
    return cache;
} catch (...) {
    std::terminate();
}

std::unordered_map<int, TextureResourceEntry>& textures() noexcept try {
    static std::unordered_map<int, TextureResourceEntry> entries;
    return entries;
} catch (...) {
    std::terminate();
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

std::unordered_map<int, ModelResourceEntry>& models() noexcept try {
    static std::unordered_map<int, ModelResourceEntry> entries;
    return entries;
} catch (...) {
    std::terminate();
}

// Root directory under which registered (project-root-relative) model asset
// paths resolve on disk, discovered once per process and reused for the rest
// of its lifetime (design.md Decision 2). Cleared alongside the rest of the
// model store so headless tests get a clean slate between cases.
std::optional<std::filesystem::path>& cached_asset_root() noexcept {
    static std::optional<std::filesystem::path> root;
    return root;
}

// Handles that already produced a missing-model diagnostic (at most one per asset).
std::unordered_set<std::uint32_t>& diagnosed_missing_model_handles() noexcept try {
    static std::unordered_set<std::uint32_t> handles;
    return handles;
} catch (...) {
    std::terminate();
}

// (model runtime id, clip index) pairs that already produced an invalid-clip
// diagnostic (at most one per pair, dsl-model-animation D3).
std::unordered_set<std::uint64_t>& diagnosed_invalid_clips() noexcept try {
    static std::unordered_set<std::uint64_t> keys;
    return keys;
} catch (...) {
    std::terminate();
}

constexpr int kMaxMeshLights        = 4;
constexpr int kPointLightType       = 1;
constexpr int kDirectionalLightType = 2;

// Fixed tessellation for placeholder sphere geometry (design.md risk
// mitigation: a shared default for every sphere-shaped mesh asset, not
// per-entity-tunable, matching GenMeshCube's fixed 1x1x1 unit size).
// Only used by the real (non-fake) GenMeshSphere call below; the
// CACTUS_RAYLIB_FAKE headless build never reaches it.
#ifndef CACTUS_RAYLIB_FAKE
constexpr int kPlaceholderSphereRings  = 16;
constexpr int kPlaceholderSphereSlices = 16;
#endif

// Maximum bones the skinned shader supports; must match MAX_BONES in the
// skinned vertex shader (128 mat4 = 512 vec4 uniform components, within the
// GL 3.3 guaranteed 1024). Models exceeding this render unskinned (D2).
constexpr int kMaxSkinningBones = 128;

// raylib 6.0 bakes glTF clips at GLTF_FRAMERATE = 60 keyframes per second
// (rmodels.c), so animation frame = time in seconds * this rate. Pinned here;
// re-verify against GLTF_FRAMERATE on any raylib upgrade.
constexpr float kGltfKeyframesPerSecond = 60.0F;

#if defined(__EMSCRIPTEN__) || defined(PLATFORM_WEB)
constexpr const char* kLightingVertexShader = R"(#version 100

attribute vec3 vertexPosition;
attribute vec2 vertexTexCoord;
attribute vec3 vertexNormal;
attribute vec4 vertexColor;

uniform mat4 mvp;
uniform mat4 matModel;
uniform mat4 matNormal;

varying vec3 fragPosition;
varying vec2 fragTexCoord;
varying vec4 fragColor;
varying vec3 fragNormal;

void main()
{
    fragPosition = vec3(matModel*vec4(vertexPosition, 1.0));
    fragTexCoord = vertexTexCoord;
    fragColor = vertexColor;
    fragNormal = normalize(vec3(matNormal*vec4(vertexNormal, 1.0)));
    gl_Position = mvp*vec4(vertexPosition, 1.0);
}
)";

constexpr const char* kLightingFragmentShader = R"(#version 100

precision mediump float;

varying vec3 fragPosition;
varying vec2 fragTexCoord;
varying vec3 fragNormal;

uniform sampler2D texture0;
uniform vec4 colDiffuse;
// Smooth voxel surfaces: xyz is the volume origin, w is 1 / cell_size; w = 0
// keeps the mesh's own texture coordinates.
uniform vec4 triplanar;
// Flipbook textures: x is the frame shown, y the frames in the vertical strip; y <= 1 is a still texture.
uniform vec2 flipbook;

vec2 framed(vec2 uv)
{
    if (flipbook.y <= 1.0) return uv;
    return vec2(uv.x, (fract(uv.y) + flipbook.x)/flipbook.y);
}

#define MAX_LIGHTS 4
#define LIGHT_POINT 1
#define LIGHT_DIRECTIONAL 2

struct Light {
    int enabled;
    int type;
    vec3 position;
    vec3 target;
    vec4 color;
};

uniform Light lights[MAX_LIGHTS];
uniform vec4 ambient;
uniform vec3 viewPos;

void main()
{
    vec4 texelColor = texture2D(texture0, framed(fragTexCoord));
    vec3 normal = normalize(fragNormal);
    if (triplanar.w > 0.0)
    {
        vec3 cell = (fragPosition - triplanar.xyz)*triplanar.w;
        vec3 blend = pow(abs(normal), vec3(4.0));
        blend /= blend.x + blend.y + blend.z;
        texelColor = texture2D(texture0, framed(vec2(cell.z, -cell.y)))*blend.x +
                     texture2D(texture0, framed(cell.xz))*blend.y +
                     texture2D(texture0, framed(vec2(cell.x, -cell.y)))*blend.z;
    }
    vec3 lightDot = vec3(0.0);
    vec3 viewD = normalize(viewPos - fragPosition);
    vec3 specular = vec3(0.0);

    for (int i = 0; i < MAX_LIGHTS; i++)
    {
        if (lights[i].enabled == 1 && (lights[i].type == LIGHT_POINT || lights[i].type == LIGHT_DIRECTIONAL))
        {
            // Point lights carry a world position to aim at fragPosition; directional
            // lights carry a pre-normalized surface-to-light unit vector directly in
            // the same `position` uniform slot (see apply_lights_to).
            vec3 light = (lights[i].type == LIGHT_POINT) ? normalize(lights[i].position - fragPosition) : lights[i].position;
            float NdotL = max(dot(normal, light), 0.0);
            lightDot += lights[i].color.rgb*NdotL;

            float specCo = 0.0;
            if (NdotL > 0.0) specCo = pow(max(0.0, dot(viewD, reflect(-(light), normal))), 16.0);
            specular += specCo*lights[i].color.rgb;
        }
    }

    vec3 litColor = texelColor.rgb*((colDiffuse.rgb + specular)*lightDot);
    litColor += texelColor.rgb*(ambient.rgb/10.0)*colDiffuse.rgb;
    gl_FragColor = vec4(pow(litColor, vec3(1.0/2.2)), texelColor.a*colDiffuse.a);
}
)";

// Skinned variant of the lit vertex shader (dsl-model-animation D2): bone
// attributes skin position and normal; the fragment shader is shared.
// MAX_BONES must match kMaxSkinningBones.
constexpr const char* kSkinnedLightingVertexShader = R"(#version 100

attribute vec3 vertexPosition;
attribute vec2 vertexTexCoord;
attribute vec3 vertexNormal;
attribute vec4 vertexColor;
attribute vec4 vertexBoneIndices;
attribute vec4 vertexBoneWeights;

#define MAX_BONES 128

uniform mat4 mvp;
uniform mat4 matModel;
uniform mat4 matNormal;
uniform mat4 boneMatrices[MAX_BONES];

varying vec3 fragPosition;
varying vec2 fragTexCoord;
varying vec4 fragColor;
varying vec3 fragNormal;

void main()
{
    int boneIndex0 = int(vertexBoneIndices.x);
    int boneIndex1 = int(vertexBoneIndices.y);
    int boneIndex2 = int(vertexBoneIndices.z);
    int boneIndex3 = int(vertexBoneIndices.w);

    vec4 skinnedPosition =
        vertexBoneWeights.x*(boneMatrices[boneIndex0]*vec4(vertexPosition, 1.0)) +
        vertexBoneWeights.y*(boneMatrices[boneIndex1]*vec4(vertexPosition, 1.0)) +
        vertexBoneWeights.z*(boneMatrices[boneIndex2]*vec4(vertexPosition, 1.0)) +
        vertexBoneWeights.w*(boneMatrices[boneIndex3]*vec4(vertexPosition, 1.0));

    vec3 skinnedNormal =
        vertexBoneWeights.x*(boneMatrices[boneIndex0]*vec4(vertexNormal, 0.0)).xyz +
        vertexBoneWeights.y*(boneMatrices[boneIndex1]*vec4(vertexNormal, 0.0)).xyz +
        vertexBoneWeights.z*(boneMatrices[boneIndex2]*vec4(vertexNormal, 0.0)).xyz +
        vertexBoneWeights.w*(boneMatrices[boneIndex3]*vec4(vertexNormal, 0.0)).xyz;

    fragPosition = vec3(matModel*skinnedPosition);
    fragTexCoord = vertexTexCoord;
    fragColor = vertexColor;
    fragNormal = normalize(vec3(matNormal*vec4(skinnedNormal, 0.0)));
    gl_Position = mvp*skinnedPosition;
}
)";
#else
constexpr const char* kLightingVertexShader = R"(#version 330

in vec3 vertexPosition;
in vec2 vertexTexCoord;
in vec3 vertexNormal;
in vec4 vertexColor;

uniform mat4 mvp;
uniform mat4 matModel;
uniform mat4 matNormal;

out vec3 fragPosition;
out vec2 fragTexCoord;
out vec4 fragColor;
out vec3 fragNormal;

void main()
{
    fragPosition = vec3(matModel*vec4(vertexPosition, 1.0));
    fragTexCoord = vertexTexCoord;
    fragColor = vertexColor;
    fragNormal = normalize(vec3(matNormal*vec4(vertexNormal, 1.0)));
    gl_Position = mvp*vec4(vertexPosition, 1.0);
}
)";

constexpr const char* kLightingFragmentShader = R"(#version 330

in vec3 fragPosition;
in vec2 fragTexCoord;
in vec3 fragNormal;

uniform sampler2D texture0;
uniform vec4 colDiffuse;
// Smooth voxel surfaces: xyz is the volume origin, w is 1 / cell_size; w = 0
// keeps the mesh's own texture coordinates.
uniform vec4 triplanar;
// Flipbook textures: x is the frame shown, y the frames in the vertical strip; y <= 1 is a still texture.
uniform vec2 flipbook;

vec2 framed(vec2 uv)
{
    if (flipbook.y <= 1.0) return uv;
    return vec2(uv.x, (fract(uv.y) + flipbook.x)/flipbook.y);
}

out vec4 finalColor;

#define MAX_LIGHTS 4
#define LIGHT_POINT 1
#define LIGHT_DIRECTIONAL 2

struct Light {
    int enabled;
    int type;
    vec3 position;
    vec3 target;
    vec4 color;
};

uniform Light lights[MAX_LIGHTS];
uniform vec4 ambient;
uniform vec3 viewPos;

void main()
{
    vec4 texelColor = texture(texture0, framed(fragTexCoord));
    vec3 normal = normalize(fragNormal);
    if (triplanar.w > 0.0)
    {
        vec3 cell = (fragPosition - triplanar.xyz)*triplanar.w;
        vec3 blend = pow(abs(normal), vec3(4.0));
        blend /= blend.x + blend.y + blend.z;
        texelColor = texture(texture0, framed(vec2(cell.z, -cell.y)))*blend.x +
                     texture(texture0, framed(cell.xz))*blend.y +
                     texture(texture0, framed(vec2(cell.x, -cell.y)))*blend.z;
    }
    vec3 lightDot = vec3(0.0);
    vec3 viewD = normalize(viewPos - fragPosition);
    vec3 specular = vec3(0.0);

    for (int i = 0; i < MAX_LIGHTS; i++)
    {
        if (lights[i].enabled == 1 && (lights[i].type == LIGHT_POINT || lights[i].type == LIGHT_DIRECTIONAL))
        {
            // Point lights carry a world position to aim at fragPosition; directional
            // lights carry a pre-normalized surface-to-light unit vector directly in
            // the same `position` uniform slot (see apply_lights_to).
            vec3 light = (lights[i].type == LIGHT_POINT) ? normalize(lights[i].position - fragPosition) : lights[i].position;
            float NdotL = max(dot(normal, light), 0.0);
            lightDot += lights[i].color.rgb*NdotL;

            float specCo = 0.0;
            if (NdotL > 0.0) specCo = pow(max(0.0, dot(viewD, reflect(-(light), normal))), 16.0);
            specular += specCo*lights[i].color.rgb;
        }
    }

    vec3 litColor = texelColor.rgb*((colDiffuse.rgb + specular)*lightDot);
    litColor += texelColor.rgb*(ambient.rgb/10.0)*colDiffuse.rgb;
    finalColor = vec4(pow(litColor, vec3(1.0/2.2)), texelColor.a*colDiffuse.a);
}
)";

// Skinned variant of the lit vertex shader (dsl-model-animation D2): bone
// attributes skin position and normal; the fragment shader is shared.
// MAX_BONES must match kMaxSkinningBones.
constexpr const char* kSkinnedLightingVertexShader = R"(#version 330

in vec3 vertexPosition;
in vec2 vertexTexCoord;
in vec3 vertexNormal;
in vec4 vertexColor;
in vec4 vertexBoneIndices;
in vec4 vertexBoneWeights;

#define MAX_BONES 128

uniform mat4 mvp;
uniform mat4 matModel;
uniform mat4 matNormal;
uniform mat4 boneMatrices[MAX_BONES];

out vec3 fragPosition;
out vec2 fragTexCoord;
out vec4 fragColor;
out vec3 fragNormal;

void main()
{
    int boneIndex0 = int(vertexBoneIndices.x);
    int boneIndex1 = int(vertexBoneIndices.y);
    int boneIndex2 = int(vertexBoneIndices.z);
    int boneIndex3 = int(vertexBoneIndices.w);

    vec4 skinnedPosition =
        vertexBoneWeights.x*(boneMatrices[boneIndex0]*vec4(vertexPosition, 1.0)) +
        vertexBoneWeights.y*(boneMatrices[boneIndex1]*vec4(vertexPosition, 1.0)) +
        vertexBoneWeights.z*(boneMatrices[boneIndex2]*vec4(vertexPosition, 1.0)) +
        vertexBoneWeights.w*(boneMatrices[boneIndex3]*vec4(vertexPosition, 1.0));

    vec3 skinnedNormal =
        vertexBoneWeights.x*(boneMatrices[boneIndex0]*vec4(vertexNormal, 0.0)).xyz +
        vertexBoneWeights.y*(boneMatrices[boneIndex1]*vec4(vertexNormal, 0.0)).xyz +
        vertexBoneWeights.z*(boneMatrices[boneIndex2]*vec4(vertexNormal, 0.0)).xyz +
        vertexBoneWeights.w*(boneMatrices[boneIndex3]*vec4(vertexNormal, 0.0)).xyz;

    fragPosition = vec3(matModel*skinnedPosition);
    fragTexCoord = vertexTexCoord;
    fragColor = vertexColor;
    fragNormal = normalize(vec3(matNormal*vec4(skinnedNormal, 0.0)));
    gl_Position = mvp*skinnedPosition;
}
)";
#endif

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

LightingShaderState& lighting_shader_state() noexcept {
    static LightingShaderState state{};
    return state;
}

// Skinned shader variant state (dsl-model-animation D2): the same lighting
// uniforms resolved against the skinned program, plus bone locations stored in
// shader.locs so raylib's DrawMesh binds the bone attribute VBOs.
LightingShaderState& skinned_lighting_shader_state() noexcept {
    static LightingShaderState state{};
    return state;
}

#ifndef CACTUS_RAYLIB_FAKE
std::string light_uniform_name(const int index, const std::string_view field) {
    std::string result{"lights["};
    result += std::to_string(index);
    result += "].";
    result += field;
    return result;
}
#endif

void reset_lighting_shader_state(LightingShaderState& state) noexcept {
    state = {};
    state.enabled_locs.fill(-1);
    state.type_locs.fill(-1);
    state.position_locs.fill(-1);
    state.target_locs.fill(-1);
    state.color_locs.fill(-1);
}

bool load_lighting_shader(LightingShaderState& state, const char* vertex_src, const char* fragment_src) {
#ifdef CACTUS_RAYLIB_FAKE
    // Shader compilation (LoadShaderFromMemory) and GetShaderLocation both
    // need a real GL context, which headless behavioral tests never create.
    // Every caller already treats "no shader" as a valid, gracefully
    // degrading outcome (see ensure_lighting_shader's nullptr contract), so
    // shaders simply never load under the fake, regardless of the fake's
    // scripted window_ready — that flag is a business-logic gate (should
    // resources be considered ready), not a real-context guarantee.
    (void)state;
    (void)vertex_src;
    (void)fragment_src;
    return false;
#else
    if (!cactus::runtime::raylib::IsWindowReady()) {
        return false;
    }

    reset_lighting_shader_state(state);
    state.shader = LoadShaderFromMemory(vertex_src, fragment_src);
    if (!IsShaderValid(state.shader)) {
        reset_lighting_shader_state(state);
        return false;
    }

    state.loaded                                = true;
    state.shader.locs[SHADER_LOC_MATRIX_MODEL]  = GetShaderLocation(state.shader, "matModel");
    state.shader.locs[SHADER_LOC_MATRIX_NORMAL] = GetShaderLocation(state.shader, "matNormal");
    state.shader.locs[SHADER_LOC_VECTOR_VIEW]   = GetShaderLocation(state.shader, "viewPos");
    state.ambient_loc                           = GetShaderLocation(state.shader, "ambient");
    state.view_pos_loc                          = GetShaderLocation(state.shader, "viewPos");
    state.triplanar_loc                         = GetShaderLocation(state.shader, "triplanar");
    state.flipbook_loc                          = GetShaderLocation(state.shader, "flipbook");

    for (int i = 0; i < kMaxMeshLights; ++i) {
        const auto index    = static_cast<std::size_t>(i);
        const auto location = [&](const std::string_view field) {
            const std::string uniform = light_uniform_name(i, field);
            return GetShaderLocation(state.shader, uniform.c_str());
        };
        state.enabled_locs[index]  = location("enabled");
        state.type_locs[index]     = location("type");
        state.position_locs[index] = location("position");
        state.target_locs[index]   = location("target");
        state.color_locs[index]    = location("color");
    }

    return true;
#endif
}

Shader* ensure_lighting_shader() {
    auto& state = lighting_shader_state();
    if (state.loaded) {
        return &state.shader;
    }
    if (!load_lighting_shader(state, kLightingVertexShader, kLightingFragmentShader)) {
        return nullptr;
    }
    return &state.shader;
}

Shader* ensure_skinned_lighting_shader() {
    auto& state = skinned_lighting_shader_state();
    if (state.loaded) {
        return &state.shader;
    }
    if (!load_lighting_shader(state, kSkinnedLightingVertexShader, kLightingFragmentShader)) {
        return nullptr;
    }
    // Bone locations: the uniform-matrix upload reads BONETRANSFORMS, and
    // DrawMesh only binds the bone VBOs when the attrib locations are set.
    auto& shader                                  = state.shader;
    shader.locs[SHADER_LOC_MATRIX_BONETRANSFORMS] = GetShaderLocation(shader, "boneMatrices");
    shader.locs[SHADER_LOC_VERTEX_BONEIDS]        = GetShaderLocationAttrib(shader, "vertexBoneIndices");
    shader.locs[SHADER_LOC_VERTEX_BONEWEIGHTS]    = GetShaderLocationAttrib(shader, "vertexBoneWeights");
    return &state.shader;
}

void clear_lighting_shader() noexcept {
    for (auto* state : {&lighting_shader_state(), &skinned_lighting_shader_state()}) {
        if (state->loaded && cactus::runtime::raylib::IsWindowReady()) {
            UnloadShader(state->shader);
        }
        reset_lighting_shader_state(*state);
    }
}

// A point or directional light resolved into the single shared shape the
// shader's `position` uniform slot expects (design.md Decision 1): for point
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

// Point lights fill the shared kMaxMeshLights budget first, then directional
// lights fill whatever remains (design.md Decision 1's fill order).
LightBudget compute_light_budget() noexcept {
    LightBudget budget;
    budget.point_count = std::min(static_cast<int>(point_light_queue().size()), kMaxMeshLights);
    budget.directional_count =
        std::min(static_cast<int>(directional_light_queue().size()), kMaxMeshLights - budget.point_count);
    budget.active_lights = budget.point_count + budget.directional_count;
    return budget;
}

void apply_lights_to(const LightingShaderState& shader_state,
                     const Camera3D& camera,
                     const std::array<ResolvedLight, kMaxMeshLights>& resolved,
                     const int active_lights) {
    const Shader& shader = shader_state.shader;
    const std::array<float, 4> ambient{0.22F, 0.22F, 0.28F, 1.0F};
    const std::array<float, 3> view_pos{camera.position.x, camera.position.y, camera.position.z};
    SetShaderValue(shader, shader_state.ambient_loc, ambient.data(), SHADER_UNIFORM_VEC4);
    SetShaderValue(shader, shader_state.view_pos_loc, view_pos.data(), SHADER_UNIFORM_VEC3);

    for (int i = 0; i < kMaxMeshLights; ++i) {
        const int enabled = i < active_lights ? 1 : 0;
        int type          = kPointLightType;
        const auto zero   = Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F};
        std::array<float, 3> position{zero.x, zero.y, zero.z};
        std::array<float, 3> target{zero.x, zero.y, zero.z};
        std::array<float, 4> color{0.0F, 0.0F, 0.0F, 1.0F};

        if (i < active_lights) {
            const auto& light = resolved[static_cast<std::size_t>(i)];
            type              = light.type;
            position[0]       = light.position.x;
            position[1]       = light.position.y;
            position[2]       = light.position.z;
            color             = {light.color.r, light.color.g, light.color.b, light.color.a};
        }

        const auto index = static_cast<std::size_t>(i);
        SetShaderValue(shader, shader_state.enabled_locs[index], &enabled, SHADER_UNIFORM_INT);
        SetShaderValue(shader, shader_state.type_locs[index], &type, SHADER_UNIFORM_INT);
        SetShaderValue(shader, shader_state.position_locs[index], position.data(), SHADER_UNIFORM_VEC3);
        SetShaderValue(shader, shader_state.target_locs[index], target.data(), SHADER_UNIFORM_VEC3);
        SetShaderValue(shader, shader_state.color_locs[index], color.data(), SHADER_UNIFORM_VEC4);
    }
}

struct FrameLights {
    LightBudget budget;
    std::array<ResolvedLight, kMaxMeshLights> resolved{};
};

std::array<ResolvedLight, kMaxMeshLights> resolve_lights(const LightBudget& budget) {
    std::array<ResolvedLight, kMaxMeshLights> resolved{};
    int slot = 0;
    for (int i = 0; i < budget.point_count; ++i) {
        const auto& light                        = point_light_queue()[static_cast<std::size_t>(i)];
        resolved[static_cast<std::size_t>(slot)] =
            ResolvedLight{.type = kPointLightType, .position = light.position, .color = light.color};
        ++slot;
    }
    for (int i = 0; i < budget.directional_count; ++i) {
        const auto& light                        = directional_light_queue()[static_cast<std::size_t>(i)];
        const Vector3 to_light                   = Vector3Normalize(Vector3Negate(light.direction));
        resolved[static_cast<std::size_t>(slot)] =
            ResolvedLight{.type = kDirectionalLightType, .position = to_light, .color = light.color};
        ++slot;
    }
    return resolved;
}

// This frame's lights as the shader gets them, recorded so tests see them without a window.
FrameLights note_frame_lights() {
    const LightBudget budget        = compute_light_budget();
    const FrameLights lights{.budget = budget, .resolved = resolve_lights(budget)};
    auto& debug                     = render_debug_state_storage();
    debug.active_point_lights       = budget.point_count;
    debug.active_directional_lights = budget.directional_count;
    debug.used_lit_mesh_shader      = budget.active_lights > 0;
    debug.uploaded_light_colors.clear();
    debug.uploaded_light_positions.clear();
    for (int i = 0; i < budget.active_lights; ++i) {
        const auto& light = lights.resolved[static_cast<std::size_t>(i)];
        debug.uploaded_light_colors.push_back(light.color);
        debug.uploaded_light_positions.push_back(light.position);
    }
    return lights;
}

void apply_lights(const Camera3D& camera) {
    const auto [budget, resolved] = note_frame_lights();

    // Both variants share the fragment lighting model, so both must see the
    // same light uniforms. The skinned variant is ensured here (not only at
    // model-bind time) so a skinned model loading mid-flush is lit the same
    // frame it first appears.
    if (ensure_lighting_shader() != nullptr) {
        apply_lights_to(lighting_shader_state(), camera, resolved, budget.active_lights);
    }
    if (ensure_skinned_lighting_shader() != nullptr) {
        apply_lights_to(skinned_lighting_shader_state(), camera, resolved, budget.active_lights);
    }
}

void note_missing_asset() noexcept {
    ++render_debug_state_storage().missing_assets;
}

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

// A material's 8-bit diffuse color times a tint, converted once.
[[nodiscard]] Color tinted_material_color(const Color material, const CactusColor tint) noexcept {
    return to_raylib_color(color_from_raylib(material) * tint);
}

}  // namespace

MeshPlaceholderShape placeholder_mesh_shape(const std::string_view asset_id) noexcept {
    if (asset_id.contains("sphere")) {
        return MeshPlaceholderShape::Sphere;
    }
    return MeshPlaceholderShape::Cube;
}

namespace {

// A drawing rule samples this 1x1 #00000000 texture where its texture is missing.
struct TransparentTexture {
    Texture2D texture{};
    bool loaded{false};
};

TransparentTexture& transparent_texture_storage() noexcept {
    static TransparentTexture storage;
    return storage;
}

// Missing texture handles a drawing rule already noted, once each.
std::unordered_set<std::uint32_t>& diagnosed_missing_drawing_textures() noexcept try {
    static std::unordered_set<std::uint32_t> handles;
    return handles;
} catch (...) {
    std::terminate();
}

void clear_transparent_texture() noexcept {
    auto& storage = transparent_texture_storage();
#ifndef CACTUS_RAYLIB_FAKE
    if (storage.loaded && cactus::runtime::raylib::IsWindowReady()) {
        UnloadTexture(storage.texture);
    }
#endif
    storage = {};
    diagnosed_missing_drawing_textures().clear();
}

void clear_texture_store() noexcept {
    clear_transparent_texture();
    for (auto& [runtime_id, entry] : textures()) {
        (void)runtime_id;
        if (entry.image.data != nullptr) {
            UnloadImage(entry.image);
        }
#ifndef CACTUS_RAYLIB_FAKE
        if (entry.loaded && entry.owned && cactus::runtime::raylib::IsWindowReady()) {
            UnloadTexture(entry.texture);
        }
#endif
    }
    textures().clear();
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

void clear_model_store() noexcept {
    for (auto& [runtime_id, entry] : models()) {
        (void)runtime_id;
        if (entry.animations != nullptr) {
            UnloadModelAnimations(entry.animations, entry.animation_count);
        }
#ifndef CACTUS_RAYLIB_FAKE
        if (entry.loaded && cactus::runtime::raylib::IsWindowReady()) {
            UnloadModel(entry.model);
        }
#endif
    }
    models().clear();
    diagnosed_missing_model_handles().clear();
    diagnosed_invalid_clips().clear();
    cached_asset_root().reset();
}

std::string resolve_asset_path(const std::string& registered_path);

// A missing or undecodable texture shows this magenta-and-black checkerboard,
// with these dimensions for both drawing and UI measurement.
constexpr int kTextureFallbackSize   = 32;
constexpr int kTextureFallbackSquare = 8;

// Decodes a registered texture's file once, or settles on the fallback with
// one diagnostic. Needs no graphics context.
TextureResourceEntry& probe_texture(const int runtime_id) {
    auto& entry = textures()[runtime_id];
    if (entry.probed) {
        return entry;
    }
    entry.probed            = true;
    const std::string path  = shared_asset_registry().asset_id_for_runtime(AssetKind::Texture, runtime_id);
    const std::string found = resolve_asset_path(path);
    if (!path.empty() && FileExists(found.c_str())) {
        ++render_debug_state_storage().texture_file_loads;
        entry.image = LoadImage(found.c_str());
    }
    if (entry.image.data == nullptr || entry.image.width <= 0 || entry.image.height <= 0) {
        render_debug_state_storage().texture_diagnostics.push_back("texture file missing or unreadable: " + path);
        note_missing_asset();
        if (entry.image.data != nullptr) {
            UnloadImage(entry.image);
        }
        entry.image = GenImageChecked(
            kTextureFallbackSize, kTextureFallbackSize, kTextureFallbackSquare, kTextureFallbackSquare, MAGENTA, BLACK);
        entry.fallback = true;
    }
    entry.width  = entry.image.width;
    entry.height = entry.image.height;
    return entry;
}

Texture2D* ensure_texture_resource(const int runtime_id) {
    if (runtime_id < 0) {
        return nullptr;
    }
    auto& entry = probe_texture(runtime_id);
    if (!entry.loaded) {
        if (!cactus::runtime::raylib::IsWindowReady()) {
            return nullptr;
        }
#ifdef CACTUS_RAYLIB_FAKE
        // Headless tests have no GL context to upload into; the fake's
        // DrawTexturePro records the Texture2D by value, so a handle that
        // carries the decoded size is enough.
        entry.texture = Texture2D{.id      = static_cast<unsigned int>(runtime_id) + 1U,
                                  .width   = entry.width,
                                  .height  = entry.height,
                                  .mipmaps = 1,
                                  .format  = entry.image.format};
#else
        entry.texture = LoadTextureFromImage(entry.image);
        SetTextureWrap(entry.texture, TEXTURE_WRAP_REPEAT);
#endif
        UnloadImage(entry.image);
        entry.image  = Image{};
        entry.loaded = true;
        entry.owned  = true;
    }
    return &entry.texture;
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

// Record a diagnostic for a model load failure. Callers guarantee this runs at
// most once per asset (the entry's `failed` or `loaded` flag flips exactly once).
void record_model_load_failure(const std::string& message) {
    render_debug_state_storage().model_diagnostics.push_back(message);
    note_missing_asset();
}

#ifdef CACTUS_RAYLIB_FAKE
// LoadModel parses the GLB *and* uploads its meshes/textures to the GPU;
// headless behavioral tests never create a real GL context. Every fake
// model shares one static, unskinned, single-submesh placeholder — the
// fake's DrawMesh only records its Mesh/Material arguments by value, and
// per-entity attribution comes from the caller-supplied transform, not from
// mesh/material content, so sharing is safe. boneMatrices stays null so
// upload_skinned_pose (which needs a real GL context too) no-ops.
Model fake_model_resource() noexcept {
    static Mesh mesh{};
    static MaterialMap material_maps[1]{{.texture = {}, .color = WHITE, .value = 0.0F}};
    static Material material{.shader = {}, .maps = material_maps, .params = {}};
    static int mesh_material[1]{0};

    Model model{};
    model.transform     = MatrixIdentity();
    model.meshCount     = 1;
    model.materialCount = 1;
    model.meshes        = &mesh;
    model.materials     = &material;
    model.meshMaterial  = mesh_material;
    return model;
}
#endif

// Registered model paths are baked project-root-relative at compile time
// (dsl-asset-declarations); the running process's cwd may not match the
// compiler's cwd (e.g. an example launched from build/ rather than the repo
// root). Try the working directory first (preserves what already works),
// then the executable's own directory and a bounded chain of its ancestors
// (design.md Decision 2). Returns nullopt if nothing resolves, leaving the
// caller to fail exactly as it does today.
constexpr int kAssetRootSearchMaxAncestors = 8;

std::optional<std::filesystem::path> discover_asset_root(const std::string& registered_path) {
    namespace fs = std::filesystem;
    std::error_code ec;

    fs::path cwd = fs::current_path(ec);
    if (!ec && fs::exists(cwd / registered_path, ec)) {
        return cwd;
    }

    fs::path candidate = fs::path(GetApplicationDirectory());
    for (int depth = 0; depth <= kAssetRootSearchMaxAncestors; ++depth) {
        ec.clear();
        if (fs::exists(candidate / registered_path, ec)) {
            return candidate;
        }
        fs::path parent = candidate.parent_path();
        if (parent == candidate) {
            break;
        }
        candidate = std::move(parent);
    }
    return std::nullopt;
}

// Resolves a registered model path to the path the runtime should actually
// open, discovering (and caching) the root directory on first use. Falls
// back to the registered path unchanged when no root has been found yet, so
// the caller's existing FileExists-fails-once bookkeeping still applies.
std::string resolve_asset_path(const std::string& registered_path) {
    if (registered_path.empty()) {
        return registered_path;
    }
    auto& cached = cached_asset_root();
    if (!cached.has_value()) {
        cached = discover_asset_root(registered_path);
    }
    if (!cached.has_value()) {
        return registered_path;
    }
    return (*cached / registered_path).string();
}

// Lazily load a registered model on first render-time use (dsl-model-assets
// D3/D4/D6). Missing or empty files mark the entry failed — the draw is
// skipped without placeholder geometry and the load is never retried.
Model* ensure_model_resource(const int runtime_id) {
    if (runtime_id < 0) {
        return nullptr;
    }
    const auto it = models().find(runtime_id);
    if (it == models().end()) {
        return nullptr;
    }
    auto& entry = it->second;
    if (entry.failed) {
        return nullptr;
    }
    if (entry.loaded) {
        return &entry.model;
    }
    const std::string resolved_path = resolve_asset_path(entry.path);
    if (entry.path.empty() || !FileExists(resolved_path.c_str())) {
        entry.failed = true;
        record_model_load_failure("model file missing: " + entry.path);
        return nullptr;
    }
    if (!cactus::runtime::raylib::IsWindowReady()) {
        return nullptr;
    }
#ifdef CACTUS_RAYLIB_FAKE
    entry.model = fake_model_resource();
#else
    entry.model = LoadModel(resolved_path.c_str());
#endif
    if (entry.model.meshCount == 0) {
        entry.failed = true;
        record_model_load_failure("model load failed: " + entry.path);
        return nullptr;
    }
    // Bind every embedded material to the lit shader — the skinned variant
    // when the model has a skeleton within the bone limit, the static variant
    // otherwise (dsl-model-animation D2). raylib already mapped each
    // material's baseColorFactor into the albedo map color, which the lit
    // shader multiplies through (D6).
    const int bone_count = entry.model.skeleton.boneCount;
    if (bone_count > kMaxSkinningBones) {
        record_model_load_failure("model exceeds " + std::to_string(kMaxSkinningBones) +
                                  "-bone skinning limit, rendering unskinned: " + entry.path);
    }
    entry.skinned  = bone_count > 0 && bone_count <= kMaxSkinningBones;
    Shader* shader = entry.skinned ? ensure_skinned_lighting_shader() : ensure_lighting_shader();
    if (entry.skinned && shader == nullptr) {
        entry.skinned = false;
        shader        = ensure_lighting_shader();
    }
    if (shader != nullptr) {
        for (int i = 0; i < entry.model.materialCount; ++i) {
            entry.model.materials[i].shader = *shader;
        }
    }
    entry.loaded = true;
    return &entry.model;
}

// Lazily load clip data beside the model (dsl-model-animation D4). The load is
// attempted once; a missing file or clip-less model leaves the count at zero.
// LoadModelAnimations only parses the file's animation channels — no GPU
// upload, no window — so it runs the same way under CACTUS_RAYLIB_FAKE as it
// does for a real build (proved headless-without-a-window already by
// model_animation_duration's own real-raylib unit tests); the fake model's
// placeholder mesh (see fake_model_resource) is a separate, render-only
// concern this doesn't touch.
void ensure_model_animations(ModelResourceEntry& entry) {
    if (entry.animations_load_attempted) {
        return;
    }
    entry.animations_load_attempted = true;
    const std::string resolved_path = resolve_asset_path(entry.path);
    if (entry.path.empty() || !FileExists(resolved_path.c_str())) {
        return;
    }
    entry.animations = LoadModelAnimations(resolved_path.c_str(), &entry.animation_count);
    if (entry.animations == nullptr) {
        entry.animation_count = 0;
    }
}

// Resolve an animated submission's clip to animation data. Out-of-range or
// clip-less state degrades to bind pose (nullptr) with at most one diagnostic
// per (asset, clip) pair (dsl-model-animation D3).
const ModelAnimation* resolve_animation_clip(ModelResourceEntry& entry, const int runtime_id, const int clip) {
    ensure_model_animations(entry);
    if (clip >= 0 && clip < entry.animation_count) {
        return &entry.animations[clip];
    }
    const std::uint64_t key =
        (static_cast<std::uint64_t>(static_cast<std::uint32_t>(runtime_id)) << 32U) | static_cast<std::uint32_t>(clip);
    if (diagnosed_invalid_clips().insert(key).second) {
        render_debug_state_storage().model_diagnostics.push_back(
            "invalid animation clip " + std::to_string(clip) + " (model has " + std::to_string(entry.animation_count) +
            "): " + entry.path);
    }
    return nullptr;
}

// Re-pose the shared scratch model for one submission and upload its bone
// matrices to the skinned shader, mirroring DrawModelEx's upload (rmodels.c) —
// DrawMesh alone does not upload them. The pose buffer is shared across every
// entity using this model, so the upload must stay immediately before the
// submission's draws; do not reorder across submissions (D1). A null clip
// renders the bind pose.
void upload_skinned_pose(Model& model, const ModelAnimation* clip_anim, const float time) {
    if (model.boneMatrices == nullptr) {
        return;
    }
    if (clip_anim != nullptr && clip_anim->keyframeCount > 0) {
        // Wrap defensively: authored time is wrapped by the animation rule,
        // but time is writable and negative frames would index out of bounds
        // inside UpdateModelAnimation.
        const auto frame_count = static_cast<float>(clip_anim->keyframeCount);
        const float raw_frame  = time * kGltfKeyframesPerSecond;
        float frame            = 0.0F;
        if (raw_frame >= frame_count && raw_frame < frame_count + 1.0F) {
            // ModelPlayback's Once mode parks `time` exactly at duration on
            // completion rather than wrapping it (add-model-animation-
            // lifecycle-events); UpdateModelAnimation treats a frame of
            // exactly frame_count as frame 0 (raylib wraps via modulo), which
            // would render the clip's start pose instead of its end pose.
            frame = frame_count - 1.0F;
        } else {
            frame = std::fmod(raw_frame, frame_count);
            if (frame < 0.0F) {
                frame += frame_count;
            }
        }
        UpdateModelAnimation(model, *clip_anim, frame);
    } else {
        // Bind pose: identity bone matrices (an earlier submission may have
        // left another entity's pose in the scratch buffer).
        for (int b = 0; b < model.skeleton.boneCount; ++b) {
            model.boneMatrices[b] = MatrixIdentity();
        }
    }
    if (Shader* skinned = ensure_skinned_lighting_shader(); skinned != nullptr) {
        rlEnableShader(skinned->id);
        rlSetUniformMatrices(
            skinned->locs[SHADER_LOC_MATRIX_BONETRANSFORMS], model.boneMatrices, model.skeleton.boneCount);
    }
}

Matrix mesh_transform_matrix(const MeshSubmission& submission) noexcept {
    const Matrix scale       = MatrixScale(submission.scale.x, submission.scale.y, submission.scale.z);
    const Matrix rotation    = QuaternionToMatrix(submission.rotation);
    const Matrix translation = MatrixTranslate(submission.position.x, submission.position.y, submission.position.z);
    return MatrixMultiply(MatrixMultiply(scale, rotation), translation);
}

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

std::uint64_t& render_frame_counter() noexcept {
    static std::uint64_t frame = 1;
    return frame;
}

std::uint64_t& voxel_epoch() noexcept {
    static std::uint64_t epoch = 0;
    return epoch;
}

entt::entity& active_viewport_storage() noexcept {
    static entt::entity viewport{entt::null};
    return viewport;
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

void flush_model_queue() noexcept try {
    if (model_queue().empty()) {
        return;
    }

    render_debug_state_storage().used_default_3d_camera = true;
    (void)note_frame_lights();

    // Materialization still runs headless so failure bookkeeping stays
    // test-observable; only the draw calls require a window.
    const bool window_ready = cactus::runtime::raylib::IsWindowReady();
    if (window_ready) {
        const Camera3D camera = get_active_camera_3d();
        apply_lights(camera);
        begin_mode_3d(camera);
    }
    for (const auto& submission : model_queue()) {
        const auto it             = models().find(submission.model_runtime_id);
        ModelResourceEntry* entry = it != models().end() ? &it->second : nullptr;

        // Clip validation runs headless too, so invalid-clip diagnostics stay
        // test-observable (D3).
        const ModelAnimation* clip_anim = nullptr;
        if (submission.animated && entry != nullptr && !entry->failed) {
            clip_anim = resolve_animation_clip(*entry, submission.model_runtime_id, submission.clip);
        }

        // Trigger lazy load only when the entry exists and hasn't failed; avoids
        // a redundant second map lookup on already-loaded models each frame.
        Model* model =
            (entry != nullptr && !entry->failed) ? ensure_model_resource(submission.model_runtime_id) : nullptr;

        if (model == nullptr || !window_ready) {
            continue;
        }
        const Matrix xform = mesh_transform_matrix(MeshSubmission{
            .position = submission.position,
            .rotation = submission.rotation,
            .scale    = submission.scale,
        });
        if (entry->skinned) {
            upload_skinned_pose(*model, clip_anim, submission.time);
        }
        // Draw every submesh with the embedded material bound to it in the file.
        for (int i = 0; i < model->meshCount; ++i) {
            const int material_index   = model->meshMaterial[i];
            Material& material         = model->materials[material_index];
            Color& diffuse_color       = material.maps[MATERIAL_MAP_DIFFUSE].color;
            const Color embedded_color = diffuse_color;
            diffuse_color              = tinted_material_color(embedded_color, submission.tint);
            cactus::runtime::raylib::DrawMesh(model->meshes[i], material, xform);
            diffuse_color = embedded_color;
        }
        ++render_debug_state_storage().drawn_models;
    }
    if (window_ready) {
        end_mode_3d();
    }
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

void flush_text_2d_queue() noexcept {
    if (text_2d_queue().empty() || !cactus::runtime::raylib::IsWindowReady()) {
        return;
    }
    const Font font          = GetFontDefault();
    constexpr float kSpacing = 1.0F;

    Camera2D camera{};
    camera.zoom = 1.0F;
    cactus::runtime::raylib::BeginMode2D(camera);
    for (const auto& sub : text_2d_queue()) {
        const auto fs      = static_cast<float>(sub.font_size);
        const Vector2 size = MeasureTextEx(font, sub.text.c_str(), fs, kSpacing);
        const Vector2 origin{.x = size.x * 0.5F, .y = size.y * 0.5F};
        if (sub.scale.x == 1.0F && sub.scale.y == 1.0F) {
            cactus::runtime::raylib::DrawTextPro(
                font, sub.text.c_str(), sub.position, origin, sub.rotation_deg, fs, kSpacing, sub.color);
            continue;
        }
        // DrawTextPro has no per-axis scale, so scale goes through the matrix stack.
        cactus::runtime::raylib::rlPushMatrix();
        cactus::runtime::raylib::rlTranslatef(sub.position.x, sub.position.y, 0.0F);
        cactus::runtime::raylib::rlRotatef(sub.rotation_deg, 0.0F, 0.0F, 1.0F);
        cactus::runtime::raylib::rlScalef(sub.scale.x, sub.scale.y, 1.0F);
        cactus::runtime::raylib::DrawTextPro(
            font, sub.text.c_str(), Vector2{.x = 0.0F, .y = 0.0F}, origin, 0.0F, fs, kSpacing, sub.color);
        cactus::runtime::raylib::rlPopMatrix();
    }
    cactus::runtime::raylib::EndMode2D();
}

void flush_screen_label_queue() noexcept {
    if (screen_label_queue().empty() || !cactus::runtime::raylib::IsWindowReady()) {
        return;
    }
    const Font font          = GetFontDefault();
    constexpr float kSpacing = 1.0F;
    for (const auto& sub : screen_label_queue()) {
        cactus::runtime::raylib::DrawTextEx(
            font, sub.text.c_str(), sub.position, static_cast<float>(sub.font_size), kSpacing, sub.color);
    }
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

void flush_sprite_queue() noexcept try {
    if (sprite_queue().empty()) {
        return;
    }

    std::ranges::stable_sort(sprite_queue(), [](const auto& lhs, const auto& rhs) { return lhs.layer < rhs.layer; });
    render_debug_state_storage().used_default_2d_camera = true;
    render_debug_state_storage().drawn_sprite_layers.clear();
    for (const auto& submission : sprite_queue()) {
        render_debug_state_storage().drawn_sprite_layers.push_back(submission.layer);
    }

    if (!cactus::runtime::raylib::IsWindowReady()) {
        return;
    }

    Camera2D camera{};
    camera.offset   = Vector2{.x = 0.0F, .y = 0.0F};
    camera.target   = Vector2{.x = 0.0F, .y = 0.0F};
    camera.rotation = 0.0F;
    camera.zoom     = 1.0F;

    cactus::runtime::raylib::BeginMode2D(camera);
    for (const auto& submission : sprite_queue()) {
        Texture2D* texture = ensure_texture_resource(submission.runtime_id);
        if (texture == nullptr) {
            continue;
        }
        const Rectangle src{.x      = 0.0F,
                            .y      = 0.0F,
                            .width  = static_cast<float>(texture->width),
                            .height = static_cast<float>(texture->height)};
        const Rectangle dst{.x      = submission.position.x,
                            .y      = submission.position.y,
                            .width  = submission.size.x,
                            .height = submission.size.y};
        cactus::runtime::raylib::DrawTexturePro(
            *texture, src, dst, Vector2{.x = 0.0F, .y = 0.0F}, 0.0F, submission.color);
    }
    cactus::runtime::raylib::EndMode2D();
} catch (...) {
    std::terminate();
}

void submit_model_impl(const Vector3 position,
                       const Quat rotation,
                       const Vector3 scale,
                       const AssetHandle model,
                       const bool visible,
                       const bool cast_shadow,
                       const bool animated,
                       const int clip,
                       const float time,
                       const CactusColor tint) noexcept try {
    if (!visible) {
        return;
    }
    const auto resolved = shared_asset_registry().resolve(AssetKind::Model, model);
    if (!resolved.valid()) {
        note_missing_asset();
        if (diagnosed_missing_model_handles().insert(model).second) {
            render_debug_state_storage().model_diagnostics.push_back("missing model asset handle " +
                                                                     std::to_string(model));
        }
        return;
    }
    auto& entry = models()[resolved.runtime_id];
    if (entry.path.empty()) {
        entry.path = std::string{resolved.asset_id};
    }
    model_queue().push_back(ModelSubmission{
        .position         = position,
        .rotation         = rotation,
        .scale            = scale,
        .model_runtime_id = resolved.runtime_id,
        .cast_shadow      = cast_shadow,
        .tint             = tint,
        .clip             = clip,
        .time             = time,
        .animated         = animated,
    });
    render_debug_state_storage().submitted_model_colors.push_back(tint);
    ++render_debug_state_storage().submitted_models;
    if (animated) {
        render_debug_state_storage().animated_model_submissions.push_back({.clip = clip, .time = time});
    }
} catch (...) {
    std::terminate();
}
}  // namespace

RuntimeBinding bind_runtime(GeneratedProjectInfo project) noexcept {
    return RuntimeBinding{project};
}

void release_render_resources() noexcept {
    reset_render_debug_state();
}

void reset_render_debug_state() noexcept {
    render_debug_state_storage() = {};
    sprite_queue().clear();
    mesh_queue().clear();
    model_queue().clear();
    point_light_queue().clear();
    directional_light_queue().clear();
    text_2d_queue().clear();
    text_3d_queue().clear();
    screen_label_queue().clear();
    if (cactus::runtime::raylib::IsWindowReady()) {
        for (auto& [id, entry] : text_label_3d_cache()) {
            if (entry.loaded) {
                UnloadRenderTexture(entry.rt);
            }
        }
    }
    text_label_3d_cache().clear();
    release_viewport_surfaces();
    ui_queue() = UiQueue{};
    clear_voxel_store();
    flipbooks().clear();
    diagnosed_flipbooks().clear();
    clear_texture_store();
    clear_mesh_store();
    clear_material_store();
    clear_model_store();
    clear_lighting_shader();
    shared_asset_registry().clear_diagnostics();
}

const RenderDebugState& render_debug_state() noexcept {
    return render_debug_state_storage();
}

void begin_render_frame() noexcept {
    ++render_frame_counter();
    active_viewport_storage() = entt::null;
    render_debug_state_storage().voxel_faces_drawn = 0;
    render_debug_state_storage().voxel_draw_calls  = 0;
    render_debug_state_storage().voxel_draw_frames.clear();
    render_debug_state_storage().drawing_rule_draws.clear();
    flipbooks().clear();
    // A volume not drawn last frame was destroyed or replaced.
    std::erase_if(voxel_volumes(), [](auto& entry) {
        const bool stale = entry.second.synced_frame + 2 < render_frame_counter();
        if (stale) {
            release_voxel_volume(entry.second);
        }
        return stale;
    });
    sprite_queue().clear();
    mesh_queue().clear();
    model_queue().clear();
    point_light_queue().clear();
    directional_light_queue().clear();
    text_2d_queue().clear();
    text_3d_queue().clear();
    screen_label_queue().clear();
    render_debug_state_storage().used_default_2d_camera    = false;
    render_debug_state_storage().used_default_3d_camera    = false;
    render_debug_state_storage().active_point_lights       = 0;
    render_debug_state_storage().active_directional_lights = 0;
    render_debug_state_storage().used_lit_mesh_shader      = false;
    render_debug_state_storage().drawn_sprite_layers.clear();
    render_debug_state_storage().submitted_mesh_colors.clear();
    render_debug_state_storage().submitted_model_colors.clear();
    render_debug_state_storage().uploaded_light_colors.clear();
    render_debug_state_storage().uploaded_light_positions.clear();
    render_debug_state_storage().submitted_text_3d_positions.clear();
    render_debug_state_storage().submitted_text_3d_colors.clear();
    render_debug_state_storage().animated_model_submissions.clear();
}

static void flush_viewport_queues() noexcept {
    flush_voxel_queue();
    flush_mesh_queue();
    flush_model_queue();
    flush_text_3d_queue();
    flush_sprite_queue();
    flush_text_2d_queue();
    mesh_queue().clear();
    model_queue().clear();
    text_3d_queue().clear();
    sprite_queue().clear();
    point_light_queue().clear();
    directional_light_queue().clear();
    text_2d_queue().clear();
}

void draw_ui_primitive(const UiPrimitive& primitive) noexcept;
static void run_deferred_drawing_rules() noexcept;

void end_render_frame() noexcept {
    flush_viewport_queues();
    for (const auto& primitive : ui_queue().primitives) {
        draw_ui_primitive(primitive);
    }
    ui_queue() = UiQueue{};
    // Screen labels are window-global: drawn last, after all viewport/world
    // rendering, so they overlay every view (never flushed per viewport).
    flush_screen_label_queue();
    screen_label_queue().clear();
    run_deferred_drawing_rules();
}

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

VoxelSurfaceGrid* voxel_volume_begin(entt::entity volume, const VoxelVolumeDesc& desc) noexcept try {
    if (voxel_epoch() != binding_index_epoch()) {
        clear_voxel_store();
        voxel_epoch() = binding_index_epoch();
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

void set_active_viewport_entity(entt::entity viewport) noexcept {
    active_viewport_storage() = viewport;
}

entt::entity active_viewport_entity() noexcept {
    return active_viewport_storage();
}

void flush_viewport_3d() noexcept {
    flush_viewport_queues();
}

void submit_sprite(const Vector2 position,
                   const Vector2 size,
                   const Vector2 scale,
                   const CactusColor color,
                   const AssetHandle texture,
                   const bool visible,
                   const int layer) noexcept try {
    if (!visible) {
        return;
    }
    const auto resolved = shared_asset_registry().resolve(AssetKind::Texture, texture);
    if (!resolved.ready()) {
        note_missing_asset();
        return;
    }
    sprite_queue().push_back(SpriteSubmission{
        .position   = position,
        .size       = Vector2{.x = size.x * scale.x, .y = size.y * scale.y},
        .color      = color,
        .runtime_id = resolved.runtime_id,
        .layer      = layer,
    });
    ++render_debug_state_storage().submitted_sprites;
} catch (...) {
    std::terminate();
}

void advance_animated_sprite(const AssetHandle texture,
                             int& frame,
                             const int frame_count,
                             const float fps,
                             const bool playing,
                             const float dt) noexcept {
    const auto resolved = shared_asset_registry().resolve(AssetKind::Texture, texture);
    if (!resolved.valid()) {
        note_missing_asset();
        return;
    }
    if (!playing || frame_count <= 0 || fps <= 0.0F) {
        return;
    }
    const auto step = static_cast<int>(dt * fps);
    if (step <= 0) {
        return;
    }
    frame = (frame + step) % frame_count;
    ++render_debug_state_storage().advanced_animated_sprites;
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

void submit_model(const Vector3 position,
                  const Quat rotation,
                  const Vector3 scale,
                  const AssetHandle model,
                  const bool visible,
                  const bool cast_shadow,
                  const CactusColor tint) noexcept {
    submit_model_impl(position, rotation, scale, model, visible, cast_shadow, false, 0, 0.0F, tint);
}

void submit_model(const Vector3 position,
                  const Quat rotation,
                  const Vector3 scale,
                  const AssetHandle model,
                  const bool visible,
                  const bool cast_shadow,
                  const int clip,
                  const float time,
                  const CactusColor tint) noexcept {
    submit_model_impl(position, rotation, scale, model, visible, cast_shadow, true, clip, time, tint);
}

// Resolve a model handle, fill entry.path if needed, and trigger the lazy
// load (D4: introspection works before first draw). Returns {nullptr, nullptr}
// if the handle is invalid.
struct ModelEntryAccess {
    ModelResourceEntry* entry;
    Model* loaded;
};

static ModelEntryAccess prepare_model_entry(const AssetHandle model) noexcept try {
    const auto resolved = shared_asset_registry().resolve(AssetKind::Model, model);
    if (!resolved.valid()) {
        return {.entry = nullptr, .loaded = nullptr};
    }
    auto& entry = models()[resolved.runtime_id];
    if (entry.path.empty()) {
        entry.path = std::string{resolved.asset_id};
    }
    return {.entry = &entry, .loaded = ensure_model_resource(resolved.runtime_id)};
} catch (...) {
    std::terminate();
}

int model_animation_count(const AssetHandle model) noexcept try {
    auto [entry, loaded] = prepare_model_entry(model);
    if (entry == nullptr) {
        return 0;
    }
    ensure_model_animations(*entry);
    return entry->animation_count;
} catch (...) {
    std::terminate();
}

std::string model_animation_name(const AssetHandle model, const int clip) noexcept try {
    auto [entry, loaded] = prepare_model_entry(model);
    if (entry == nullptr) {
        return "";
    }
    ensure_model_animations(*entry);
    if (clip < 0 || clip >= entry->animation_count) {
        return "";
    }
    const auto& anim = entry->animations[clip];
    return std::string{anim.name, strnlen(anim.name, sizeof(anim.name))};
} catch (...) {
    std::terminate();
}

float model_animation_duration(const AssetHandle model, const int clip) noexcept try {
    auto [entry, loaded] = prepare_model_entry(model);
    if (entry == nullptr) {
        return 0.0F;
    }
    ensure_model_animations(*entry);
    if (clip < 0 || clip >= entry->animation_count) {
        return 0.0F;
    }
    return static_cast<float>(entry->animations[clip].keyframeCount) / kGltfKeyframesPerSecond;
} catch (...) {
    std::terminate();
}

namespace {

// The inclusive endpoint of a segment (segment_end below) may be the result
// of subtracting a partial remaining delta, which accumulates ordinary float
// rounding error — e.g. 0.3F - (1.0F - 0.9F) lands a few ULPs short of the
// mathematical 0.2F. A cue authored at exactly that value must still be seen
// as crossed, so only this bound tolerates a tiny slop, far below any spacing
// a game would plausibly author between two distinct cues. The exclusive
// endpoint (segment_start) is never widened: across consecutive per-frame
// calls it is always the exact value the previous call returned, and
// widening it would re-admit a cue that call already correctly crossed.
constexpr float kPlaybackEpsilon = 1e-5F;

// Forward: names crossed in (segment_start, segment_end], time-ascending.
// Reverse: names crossed in [segment_end, segment_start), time-descending.
// `cues` is already filtered to the active clip and sorted by time.
void append_crossed_cues(const bool forward,
                         const float segment_start,
                         const float segment_end,
                         const std::span<const AnimationCueEntry> cues,
                         std::vector<std::string>& out) {
    if (forward) {
        for (const auto& cue : cues) {
            if (cue.time > segment_start && cue.time <= segment_end + kPlaybackEpsilon) {
                out.push_back(cue.name);
            }
        }
        return;
    }
    for (const auto& cue : cues | std::views::reverse) {
        if (cue.time >= segment_end - kPlaybackEpsilon && cue.time < segment_start) {
            out.push_back(cue.name);
        }
    }
}

PlaybackAdvanceResult advance_once(const float old_time,
                                   const float delta,
                                   const float duration,
                                   const std::span<const AnimationCueEntry> cues) {
    const bool forward = delta > 0.0F;
    float new_time      = old_time + delta;
    bool hit_end         = false;
    if (forward && new_time >= duration) {
        new_time = duration;
        // old_time != duration (not just < duration): an out-of-range seek
        // past the endpoint must still complete exactly once, not stall
        // forever because it was never "less than" duration to begin with.
        // Idempotency against repeated calls once already parked at the
        // endpoint still holds, since a resting old_time == duration exactly.
        hit_end = old_time != duration;
    } else if (!forward && new_time <= 0.0F) {
        new_time = 0.0F;
        hit_end  = old_time != 0.0F;
    }
    PlaybackAdvanceResult result;
    append_crossed_cues(forward, old_time, new_time, cues, result.crossed_cue_names);
    result.new_time  = new_time;
    result.completed = hit_end;
    return result;
}

// Normalizes into [0, duration) defensively (mirrors the legacy fmod wrap),
// then walks one clip-boundary segment at a time — "split wrapping intervals"
// — so each traversal's cues emit in crossing order. Each segment snaps
// exactly to 0/duration when it consumes the full room to the boundary,
// rather than trusting current +/- step to land there bit-exact.
PlaybackAdvanceResult advance_loop(const float old_time,
                                   const float delta,
                                   const float duration,
                                   const std::span<const AnimationCueEntry> cues) {
    const bool forward = delta > 0.0F;
    float current        = std::fmod(old_time, duration);
    if (current < 0.0F) {
        current += duration;
    }

    PlaybackAdvanceResult result;
    float remaining = delta;
    int guard        = 0;
    while (remaining != 0.0F && guard <= kMaxPlaybackDurationsPerUpdate) {
        ++guard;
        if (forward) {
            const float room = duration - current;
            if (room <= 0.0F) {
                current -= duration;
                continue;
            }
            if (remaining >= room) {
                append_crossed_cues(true, current, duration, cues, result.crossed_cue_names);
                remaining -= room;
                current = 0.0F;
            } else {
                const float next = current + remaining;
                append_crossed_cues(true, current, next, cues, result.crossed_cue_names);
                current   = next;
                remaining = 0.0F;
            }
        } else {
            const float room = current;
            if (room <= 0.0F) {
                current += duration;
                continue;
            }
            const float need = -remaining;
            if (need >= room) {
                append_crossed_cues(false, current, 0.0F, cues, result.crossed_cue_names);
                remaining += room;
                // 0.0F, not duration: reaching the start normalizes into the
                // canonical [0, duration) the same way the forward branch's
                // matching case snaps to 0.0F, not duration, on wrap. If
                // there's leftover budget, the next iteration's room <= 0.0F
                // guard above performs the actual wrap to duration to keep
                // walking backward.
                current = 0.0F;
            } else {
                const float next = current - need;
                append_crossed_cues(false, current, next, cues, result.crossed_cue_names);
                current   = next;
                remaining = 0.0F;
            }
        }
    }
    result.new_time = current;
    return result;
}

}  // namespace

PlaybackAdvanceResult advance_model_playback(const float old_time,
                                             const float requested_delta,
                                             const float duration,
                                             const bool once,
                                             const std::span<const AnimationCueEntry> cues) noexcept try {
    if (!(duration > 0.0F) || !std::isfinite(old_time) || !std::isfinite(requested_delta) || requested_delta == 0.0F) {
        PlaybackAdvanceResult result;
        result.new_time = old_time;
        return result;
    }

    float delta                     = requested_delta;
    const float max_delta_magnitude = static_cast<float>(kMaxPlaybackDurationsPerUpdate) * duration;
    bool capped                     = false;
    if (delta > max_delta_magnitude) {
        delta  = max_delta_magnitude;
        capped = true;
    } else if (delta < -max_delta_magnitude) {
        delta  = -max_delta_magnitude;
        capped = true;
    }

    PlaybackAdvanceResult result =
        once ? advance_once(old_time, delta, duration, cues) : advance_loop(old_time, delta, duration, cues);
    result.capped = capped;
    return result;
} catch (...) {
    std::terminate();
}

PlaybackBaseline resolve_playback_baseline(const int clip,
                                           const int revision,
                                           const float authored_time,
                                           const ModelPlaybackBookkeeping& prior) noexcept {
    const bool interrupted = clip != prior.prior_clip || revision != prior.prior_revision;
    if (interrupted) {
        return PlaybackBaseline{.time = authored_time, .completed = false};
    }
    if (authored_time != prior.prior_time) {
        // Explicit seek: adopt the authored value; skipped cues are not replayed.
        return PlaybackBaseline{.time = authored_time, .completed = prior.completed};
    }
    return PlaybackBaseline{.time = prior.prior_time, .completed = prior.completed};
}

void diagnose_invalid_animation_cue(const entt::entity owner,
                                    const int clip,
                                    const float time,
                                    const std::string& name) noexcept try {
    render_debug_state_storage().model_diagnostics.push_back(
        "invalid animation cue on entity " + std::to_string(entt::to_integral(owner)) + ": clip " +
        std::to_string(clip) + " time " + std::to_string(time) + " name '" + name + "'");
} catch (...) {
    std::terminate();
}

void diagnose_capped_playback_advance(const entt::entity entity) noexcept try {
    render_debug_state_storage().model_diagnostics.push_back(
        "model playback on entity " + std::to_string(entt::to_integral(entity)) +
        " requested more than 64 clip durations of advancement in one update; clamped");
} catch (...) {
    std::terminate();
}

Vector3 model_bounds_size(const AssetHandle model) noexcept {
    constexpr Vector3 kZeroExtents{.x = 0.0F, .y = 0.0F, .z = 0.0F};
    auto [entry, loaded] = prepare_model_entry(model);
    if (loaded == nullptr) {
        return kZeroExtents;
    }
    const BoundingBox box = GetModelBoundingBox(*loaded);
    return Vector3{.x = box.max.x - box.min.x, .y = box.max.y - box.min.y, .z = box.max.z - box.min.z};
}

BoundingBox model_bounds_box(const AssetHandle model) noexcept {
    constexpr BoundingBox kZeroBox{.min = {.x = 0.0F, .y = 0.0F, .z = 0.0F}, .max = {.x = 0.0F, .y = 0.0F, .z = 0.0F}};
    auto [entry, loaded] = prepare_model_entry(model);
    if (loaded == nullptr) {
        return kZeroBox;
    }
    return GetModelBoundingBox(*loaded);
}

Vector3 model_bounds_center(const AssetHandle model) noexcept {
    const BoundingBox box = model_bounds_box(model);
    return Vector3{
        .x = (box.min.x + box.max.x) * 0.5F, .y = (box.min.y + box.max.y) * 0.5F, .z = (box.min.z + box.max.z) * 0.5F};
}

void submit_billboard(const Vector3 /*position*/,
                      const Vector2 /*size*/,
                      const CactusColor /*color*/,
                      const AssetHandle texture,
                      const bool visible) noexcept {
    if (!visible) {
        return;
    }
    const auto resolved = shared_asset_registry().resolve(AssetKind::Texture, texture);
    if (!resolved.ready()) {
        note_missing_asset();
        return;
    }
    ++render_debug_state_storage().submitted_billboards;
}

void register_point_light(const Vector3 position,
                          const CactusColor color,
                          const float range,
                          const bool enabled) noexcept try {
    if (enabled) {
        point_light_queue().push_back(PointLightSubmission{
            .position = position,
            .color    = color,
            .range    = range,
        });
        ++render_debug_state_storage().registered_point_lights;
    }
} catch (...) {
    std::terminate();
}

void register_directional_light(const Vector3 direction, const CactusColor color, const bool enabled) noexcept try {
    if (enabled) {
        directional_light_queue().push_back(DirectionalLightSubmission{
            .direction = direction,
            .color     = color,
        });
        ++render_debug_state_storage().registered_directional_lights;
    }
} catch (...) {
    std::terminate();
}

void submit_text_2d(const Vector2 position,
                    const float rotation_rad,
                    const Vector2 scale,
                    const int font_size,
                    const CactusColor color,
                    const std::string& text,
                    const bool visible) noexcept try {
    if (!visible) {
        return;
    }
    constexpr float kRadToDeg = 180.0F / std::numbers::pi_v<float>;
    text_2d_queue().push_back(TextSubmission2D{
        .position     = position,
        .rotation_deg = rotation_rad * kRadToDeg,
        .scale        = scale,
        .font_size    = font_size,
        .color        = color,
        .text         = text,
    });
} catch (...) {
    std::terminate();
}

void submit_screen_label(const Vector2 position,
                         const int font_size,
                         const CactusColor color,
                         const std::string& text,
                         const bool visible) noexcept try {
    if (!visible) {
        return;
    }
    screen_label_queue().push_back(ScreenLabelSubmission{
        .position  = position,
        .font_size = font_size,
        .color     = color,
        .text      = text,
    });
    ++render_debug_state_storage().submitted_screen_labels;
} catch (...) {
    std::terminate();
}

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

std::uint64_t generated_next_creation_ordinal() noexcept {
    static std::uint64_t next = 0;
    return next++;
}

// ── Hierarchy (hierarchy-forest) ─────────────────────────────────────────────

void HierarchyIndex::attach(entt::entity child, entt::entity parent, std::uint64_t ordinal) {
    auto& node = nodes_[child];
    if (node.carrier && node.parent == parent) {
        return;
    }
    const bool was_carrier = node.carrier;
    if (was_carrier) {
        unlink(child, node);
    }
    node.carrier = true;
    node.ordinal = ordinal;
    node.parent  = parent;
    if (!node.listed) {
        node.listed = true;
        const std::pair entry{ordinal, child};
        if (carriers_.empty() || carriers_.back() < entry) {
            carriers_.push_back(entry);
        } else {
            carriers_.insert(std::ranges::lower_bound(carriers_, entry), entry);
        }
    } else if (!was_carrier) {
        --stale_carriers_;
    }
    // A self-parent can come only from host code; it stays out of the child lists.
    if (parent != entt::null && parent != child) {
        link(child, node, parent);
    }
}

void HierarchyIndex::detach(entt::entity child) {
    const auto found = nodes_.find(child);
    if (found == nodes_.end() || !found->second.carrier) {
        return;
    }
    auto& node = found->second;
    unlink(child, node);
    node.carrier = false;
    node.parent  = entt::null;
    ++stale_carriers_;
    if (stale_carriers_ * 2 > carriers_.size()) {
        compact();
    }
}

void HierarchyIndex::clear() {
    nodes_.clear();
    carriers_.clear();
    stale_carriers_ = 0;
}

void HierarchyIndex::link(entt::entity child, Node& node, entt::entity parent) {
    auto& parent_node = nodes_[parent];
    // Children made at spawn are the youngest, so the walk from the back stops at once.
    auto after = parent_node.last_child;
    while (after != entt::null && nodes_.at(after).ordinal > node.ordinal) {
        after = nodes_.at(after).previous;
    }
    const auto before = after == entt::null ? parent_node.first_child : nodes_.at(after).next;
    node.previous     = after;
    node.next         = before;
    (after == entt::null ? parent_node.first_child : nodes_.at(after).next)    = child;
    (before == entt::null ? parent_node.last_child : nodes_.at(before).previous) = child;
}

void HierarchyIndex::unlink(entt::entity child, Node& node) {
    if (node.parent == entt::null || node.parent == child) {
        return;
    }
    const auto parent_found = nodes_.find(node.parent);
    if (parent_found == nodes_.end()) {
        return;
    }
    auto& parent_node = parent_found->second;
    (node.previous == entt::null ? parent_node.first_child : nodes_.at(node.previous).next) = node.next;
    (node.next == entt::null ? parent_node.last_child : nodes_.at(node.next).previous)      = node.previous;
    node.previous = entt::null;
    node.next     = entt::null;
    forget_if_unused(node.parent);
}

void HierarchyIndex::forget_if_unused(entt::entity entity) {
    const auto found = nodes_.find(entity);
    if (found != nodes_.end() && !found->second.carrier && !found->second.listed &&
        found->second.first_child == entt::null) {
        nodes_.erase(found);
    }
}

void HierarchyIndex::compact() {
    std::erase_if(carriers_, [&](const std::pair<std::uint64_t, entt::entity>& entry) {
        auto& node = nodes_.at(entry.second);
        if (node.carrier) {
            return false;
        }
        node.listed = false;
        return true;
    });
    for (auto it = nodes_.begin(); it != nodes_.end();) {
        const auto& node = it->second;
        it = !node.carrier && !node.listed && node.first_child == entt::null ? nodes_.erase(it) : std::next(it);
    }
    stale_carriers_ = 0;
}

const HierarchyIndex::Node* HierarchyIndex::find_node(entt::entity entity) const {
    const auto found = nodes_.find(entity);
    return found != nodes_.end() ? &found->second : nullptr;
}

entt::entity HierarchyIndex::parent_of(entt::entity entity) const {
    const auto* node = find_node(entity);
    return node != nullptr && node->carrier ? node->parent : entt::entity{entt::null};
}

entt::entity HierarchyIndex::first_child(entt::entity entity) const {
    const auto* node = find_node(entity);
    return node != nullptr ? node->first_child : entt::entity{entt::null};
}

entt::entity HierarchyIndex::last_child(entt::entity entity) const {
    const auto* node = find_node(entity);
    return node != nullptr ? node->last_child : entt::entity{entt::null};
}

entt::entity HierarchyIndex::next_sibling(entt::entity entity) const {
    const auto* node = find_node(entity);
    return node != nullptr ? node->next : entt::entity{entt::null};
}

entt::entity HierarchyIndex::previous_sibling(entt::entity entity) const {
    const auto* node = find_node(entity);
    return node != nullptr ? node->previous : entt::entity{entt::null};
}

bool reparent_would_cycle(const HierarchyIndex& index, entt::entity entity, entt::entity parent) {
    auto ancestor = parent;
    for (std::size_t steps = 0; ancestor != entt::null && steps <= index.node_count(); ++steps) {
        if (ancestor == entity) {
            return true;
        }
        ancestor = index.parent_of(ancestor);
    }
    return false;
}

namespace {

bool& hierarchy_snapshots_forced_flag() noexcept {
    static bool forced = false;
    return forced;
}

std::optional<HierarchyStrategy>& hierarchy_strategy_override() noexcept {
    static std::optional<HierarchyStrategy> strategy;
    return strategy;
}

// Whether `entity` composes onto its parent rather than standing as a root.
bool composes_onto_parent(const entt::registry& registry,
                          const HierarchyIndex& index,
                          const HierarchyPropagation& propagation,
                          entt::entity entity) {
    const auto parent = index.parent_of(entity);
    return parent != entt::null && registry.valid(parent) && propagation.has_world(parent);
}

// Composes every LocalTransform descendant of `start` onto it, parent first.
void propagate_subtree(const HierarchyIndex& index,
                       const HierarchyPropagation& propagation,
                       entt::entity start,
                       const std::function<bool(entt::entity)>* is_scope_root,
                       std::vector<entt::entity>& stack) {
    stack.push_back(start);
    while (!stack.empty()) {
        const auto parent = stack.back();
        stack.pop_back();
        index.for_each_child(parent, [&](entt::entity child) {
            count_propagated_node();
            if (!propagation.has_local_world(child) || (is_scope_root != nullptr && (*is_scope_root)(child))) {
                return;
            }
            propagation.accumulate_from_parent(parent, child);
            stack.push_back(child);
        });
    }
}

}  // namespace

void set_hierarchy_snapshots_forced(bool forced) noexcept {
    hierarchy_snapshots_forced_flag() = forced;
}

bool hierarchy_snapshots_forced() noexcept {
    return hierarchy_snapshots_forced_flag();
}

void set_hierarchy_strategy_override(std::optional<HierarchyStrategy> strategy) noexcept {
    hierarchy_strategy_override() = strategy;
}

void propagate_hierarchy(entt::registry& registry,
                         const HierarchyIndex& index,
                         const HierarchyPropagation& propagation,
                         std::span<const entt::entity> worlds,
                         HierarchyStrategy strategy) {
    if (worlds.empty()) {
        return;
    }
    strategy = hierarchy_strategy_override().value_or(strategy);
    if (strategy == HierarchyStrategy::CreationSweep) {
        for (const auto entity : worlds) {
            count_propagated_node();
            if (propagation.has_local_world(entity) && !composes_onto_parent(registry, index, propagation, entity)) {
                propagation.copy_local(entity);
            }
        }
        index.for_each_carrier([&](entt::entity entity) {
            count_propagated_node();
            if (propagation.has_local_world(entity) && composes_onto_parent(registry, index, propagation, entity)) {
                propagation.accumulate_from_parent(index.parent_of(entity), entity);
            }
        });
        return;
    }
    std::vector<entt::entity> stack;
    for (const auto entity : worlds) {
        count_propagated_node();
        const bool local = propagation.has_local_world(entity);
        if (local && composes_onto_parent(registry, index, propagation, entity)) {
            continue;
        }
        if (local) {
            propagation.copy_local(entity);
        }
        propagate_subtree(index, propagation, entity, nullptr, stack);
    }
}

void propagate_hierarchy_below(const HierarchyIndex& index,
                               const HierarchyPropagation& propagation,
                               std::span<const entt::entity> scope_roots,
                               const std::function<bool(entt::entity)>& is_scope_root) {
    std::vector<entt::entity> stack;
    for (const auto root : scope_roots) {
        if (propagation.has_world(root)) {
            propagate_subtree(index, propagation, root, &is_scope_root, stack);
        }
    }
}

void destroy_entity_recursive(entt::registry& registry, const HierarchyIndex& index, entt::entity entity) {
    if (!registry.valid(entity)) {
        return;
    }
    // Reversed, a preorder that takes the youngest child first is the postorder
    // with siblings oldest first. The bound only matters for a host-made cycle.
    std::vector<entt::entity> order;
    std::vector<entt::entity> stack{entity};
    while (!stack.empty() && order.size() <= index.node_count()) {
        const auto next = stack.back();
        stack.pop_back();
        order.push_back(next);
        index.for_each_child(next, [&](entt::entity child) { stack.push_back(child); });
    }
    for (const auto doomed : std::views::reverse(order)) {
        release_entity(registry, doomed);
    }
}

// ── Sweep-and-prune broad phase (spatial-broadphase-runtime capability) ────────

namespace {

// Slack for float rounding differences between these bounds and the narrow test.
[[nodiscard]] float bounds_slack(float center, float extent) noexcept {
    return 1e-5F * (std::abs(center) + extent);
}

[[nodiscard]] std::pair<Vector3, Vector3> bounds_around(Vector3 center, Vector3 extent) noexcept {
    const Vector3 padded{.x = extent.x + bounds_slack(center.x, extent.x),
                         .y = extent.y + bounds_slack(center.y, extent.y),
                         .z = extent.z + bounds_slack(center.z, extent.z)};
    return {Vector3Subtract(center, padded), Vector3Add(center, padded)};
}

[[nodiscard]] std::pair<Vector2, Vector2> bounds_around(Vector2 center, float extent) noexcept {
    const Vector2 padded{.x = extent + bounds_slack(center.x, extent), .y = extent + bounds_slack(center.y, extent)};
    return {Vector2Subtract(center, padded), Vector2Add(center, padded)};
}

}  // namespace

ProxyAabb2D
circle_proxy(entt::entity entity, std::uint64_t ordinal, SapSide side, Vector2 center, float radius) noexcept {
    const auto [min, max] = bounds_around(center, std::abs(radius));
    return ProxyAabb2D{.entity = entity, .ordinal = ordinal, .side = side, .min = min, .max = max};
}

ProxyAabb3D
sphere_proxy(entt::entity entity, std::uint64_t ordinal, SapSide side, Vector3 center, float radius) noexcept {
    const float extent    = std::abs(radius);
    const auto [min, max] = bounds_around(center, Vector3{.x = extent, .y = extent, .z = extent});
    return ProxyAabb3D{.entity = entity, .ordinal = ordinal, .side = side, .min = min, .max = max};
}

ProxyAabb3D box_proxy(
    entt::entity entity, std::uint64_t ordinal, SapSide side, Vector3 center, Vector3 size, Quat rotation) noexcept {
    namespace quat       = stdlib::math::quat;
    const Vector3 x_axis = Vector3Scale(quat::rotate(rotation, Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F}), size.x / 2);
    const Vector3 y_axis = Vector3Scale(quat::rotate(rotation, Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F}), size.y / 2);
    const Vector3 z_axis = Vector3Scale(quat::rotate(rotation, Vector3{.x = 0.0F, .y = 0.0F, .z = 1.0F}), size.z / 2);
    const Vector3 extent{.x = std::abs(x_axis.x) + std::abs(y_axis.x) + std::abs(z_axis.x),
                         .y = std::abs(x_axis.y) + std::abs(y_axis.y) + std::abs(z_axis.y),
                         .z = std::abs(x_axis.z) + std::abs(y_axis.z) + std::abs(z_axis.z)};
    const auto [min, max] = bounds_around(center, extent);
    return ProxyAabb3D{.entity = entity, .ordinal = ordinal, .side = side, .min = min, .max = max};
}

ProxyAabb3D
aligned_box_proxy(entt::entity entity, std::uint64_t ordinal, SapSide side, Vector3 center, Vector3 size) noexcept {
    const auto [min, max] =
        bounds_around(center, Vector3{.x = std::abs(size.x) / 2, .y = std::abs(size.y) / 2, .z = std::abs(size.z) / 2});
    return ProxyAabb3D{.entity = entity, .ordinal = ordinal, .side = side, .min = min, .max = max};
}

ProxyAabb3D segment_proxy(entt::entity entity,
                          std::uint64_t ordinal,
                          SapSide side,
                          Vector3 origin,
                          Vector3 direction,
                          float max_distance) noexcept {
    const float length = Vector3Length(direction);
    const bool usable  = std::isfinite(origin.x) && std::isfinite(origin.y) && std::isfinite(origin.z) &&
                        std::isfinite(length) && length > 0.0F && std::isfinite(max_distance) && max_distance > 0.0F;
    if (!usable) {
        constexpr float kInf = std::numeric_limits<float>::infinity();
        return ProxyAabb3D{.entity  = entity,
                           .ordinal = ordinal,
                           .side    = side,
                           .min     = Vector3{.x = kInf, .y = kInf, .z = kInf},
                           .max     = Vector3{.x = -kInf, .y = -kInf, .z = -kInf}};
    }
    const Vector3 end = Vector3Add(origin, Vector3Scale(direction, max_distance / length));
    return ProxyAabb3D{.entity  = entity,
                       .ordinal = ordinal,
                       .side    = side,
                       .min     = Vector3Min(origin, end),
                       .max     = Vector3Max(origin, end)};
}

std::optional<ProxyAabb3D> collider_proxy(entt::entity entity,
                                          std::uint64_t ordinal,
                                          SapSide side,
                                          const std::optional<physics::ColliderShape>& shape,
                                          Vector3 delta) noexcept {
    if (!shape.has_value()) {
        return std::nullopt;
    }
    const physics::Bounds bounds = physics::swept_bounds(*shape, delta);
    const Vector3 skin{.x = physics::kSkin, .y = physics::kSkin, .z = physics::kSkin};
    return ProxyAabb3D{.entity = entity,
                       .ordinal = ordinal,
                       .side    = side,
                       .min     = Vector3Subtract(bounds.min, skin),
                       .max     = Vector3Add(bounds.max, skin)};
}

namespace {

// Dimension-agnostic bounds shared by the 2D and 3D sweeps below.
template <std::size_t N>
struct SapBounds {
    std::uint64_t ordinal{0};
    SapSide side{SapSide::Left};
    std::array<float, N> min{};
    std::array<float, N> max{};
};

[[nodiscard]] std::array<float, 2> components(Vector2 v) noexcept {
    return {v.x, v.y};
}

[[nodiscard]] std::array<float, 3> components(Vector3 v) noexcept {
    return {v.x, v.y, v.z};
}

template <std::size_t N, typename Proxy>
[[nodiscard]] std::vector<SapBounds<N>> sap_bounds(std::span<const Proxy> proxies) {
    std::vector<SapBounds<N>> bounds;
    bounds.reserve(proxies.size());
    for (const auto& proxy : proxies) {
        bounds.push_back(SapBounds<N>{
            .ordinal = proxy.ordinal, .side = proxy.side, .min = components(proxy.min), .max = components(proxy.max)});
    }
    return bounds;
}

template <std::size_t N>
[[nodiscard]] int sap_select_primary_axis(const std::vector<SapBounds<N>>& bounds) noexcept {
    std::array<float, N> lo{};
    std::array<float, N> hi{};
    lo.fill(std::numeric_limits<float>::max());
    hi.fill(std::numeric_limits<float>::lowest());
    for (const auto& proxy : bounds) {
        for (std::size_t axis = 0; axis < N; ++axis) {
            const float center = (proxy.min[axis] + proxy.max[axis]) / 2;
            lo[axis]           = std::min(lo[axis], center);
            hi[axis]           = std::max(hi[axis], center);
        }
    }
    int best_axis     = 0;
    float best_spread = hi[0] - lo[0];
    for (std::size_t axis = 1; axis < N; ++axis) {
        const float spread = hi[axis] - lo[axis];
        if (spread > best_spread) {
            best_spread = spread;
            best_axis   = static_cast<int>(axis);
        }
    }
    return best_axis;
}

template <std::size_t N>
[[nodiscard]] bool sap_bounds_overlap(const SapBounds<N>& lhs, const SapBounds<N>& rhs) noexcept {
    for (std::size_t axis = 0; axis < N; ++axis) {
        if (lhs.max[axis] < rhs.min[axis] || rhs.max[axis] < lhs.min[axis]) {
            return false;
        }
    }
    return true;
}

// Both strategies verify with sap_bounds_overlap, so they agree on the candidate set.

template <std::size_t N>
[[nodiscard]] std::vector<SapCandidatePair> sap_candidates_brute_force(const std::vector<SapBounds<N>>& bounds) {
    std::vector<SapCandidatePair> result;
    for (std::size_t left = 0; left < bounds.size(); ++left) {
        if (bounds[left].side != SapSide::Left) {
            continue;
        }
        for (std::size_t right = 0; right < bounds.size(); ++right) {
            if (bounds[right].side == SapSide::Right && sap_bounds_overlap(bounds[left], bounds[right])) {
                result.push_back(SapCandidatePair{.left = left, .right = right});
            }
        }
    }
    return result;
}

template <std::size_t N>
[[nodiscard]] std::vector<SapCandidatePair> sap_candidates_swept(const std::vector<SapBounds<N>>& bounds, int axis) {
    const auto axis_index = static_cast<std::size_t>(axis);
    std::vector<std::size_t> order(bounds.size());
    std::ranges::iota(order, std::size_t{0});
    std::ranges::sort(order, [&](std::size_t lhs, std::size_t rhs) {
        if (bounds[lhs].min[axis_index] != bounds[rhs].min[axis_index]) {
            return bounds[lhs].min[axis_index] < bounds[rhs].min[axis_index];
        }
        return lhs < rhs;
    });

    std::vector<SapCandidatePair> result;
    std::array<std::vector<std::size_t>, 2> active;
    for (const auto current : order) {
        const float current_min    = bounds[current].min[axis_index];
        const bool current_is_left = bounds[current].side == SapSide::Left;
        // Only the opposite side is scanned, so only it needs pruning; pruning both
        // on every insert is quadratic when one side is large and dense.
        auto& opposite = active[current_is_left ? 1 : 0];
        std::erase_if(opposite, [&](std::size_t idx) { return bounds[idx].max[axis_index] < current_min; });
        for (const auto other : opposite) {
            if (sap_bounds_overlap(bounds[current], bounds[other])) {
                result.push_back(current_is_left ? SapCandidatePair{.left = current, .right = other}
                                                 : SapCandidatePair{.left = other, .right = current});
            }
        }
        active[current_is_left ? 0 : 1].push_back(current);
    }
    return result;
}

std::optional<std::size_t>& sap_small_domain_threshold_override() noexcept {
    static std::optional<std::size_t> override_value;
    return override_value;
}

template <std::size_t N>
void sap_sync(const std::vector<SapBounds<N>>& bounds,
              std::size_t small_domain_threshold,
              int& primary_axis,
              std::vector<SapCandidatePair>& candidates) {
    const auto effective_threshold = sap_small_domain_threshold_override().value_or(small_domain_threshold);
    const auto left_count   = static_cast<std::size_t>(std::ranges::count(bounds, SapSide::Left, &SapBounds<N>::side));
    const auto product_size = left_count * (bounds.size() - left_count);
    primary_axis            = sap_select_primary_axis(bounds);
    candidates              = product_size < effective_threshold ? sap_candidates_brute_force(bounds)
                                                                 : sap_candidates_swept(bounds, primary_axis);
    std::ranges::sort(candidates, [&](const SapCandidatePair& lhs, const SapCandidatePair& rhs) {
        return std::tuple(bounds[lhs.left].ordinal, bounds[lhs.right].ordinal, lhs.left, lhs.right) <
               std::tuple(bounds[rhs.left].ordinal, bounds[rhs.right].ordinal, rhs.left, rhs.right);
    });
}

}  // namespace

std::optional<std::size_t> sap_small_domain_threshold_override_for_testing() noexcept {
    return sap_small_domain_threshold_override();
}

void set_sap_small_domain_threshold_override_for_testing(std::optional<std::size_t> threshold) noexcept {
    sap_small_domain_threshold_override() = threshold;
}

namespace {
std::uint64_t& binding_index_epoch_storage() noexcept {
    static std::uint64_t epoch = 1;
    return epoch;
}

BindingIndexTracker*& first_binding_index_tracker() noexcept {
    static BindingIndexTracker* first = nullptr;
    return first;
}

// A member covering more grid cells than this is kept aside instead.
constexpr std::int64_t kGridCellsPerMemberLimit = 64;
// Inserts a static grid scans on every query before it merges them.
constexpr std::size_t kGridSideListMax = 256;

[[nodiscard]] bool finite_bounds(Vector3 min, Vector3 max) noexcept {
    return std::isfinite(min.x) && std::isfinite(min.y) && std::isfinite(min.z) && std::isfinite(max.x) &&
           std::isfinite(max.y) && std::isfinite(max.z);
}

[[nodiscard]] bool same_bounds(Vector3 a_min, Vector3 a_max, Vector3 b_min, Vector3 b_max) noexcept {
    return a_min.x == b_min.x && a_min.y == b_min.y && a_min.z == b_min.z && a_max.x == b_max.x &&
           a_max.y == b_max.y && a_max.z == b_max.z;
}

using GridCell = std::array<std::int64_t, 3>;

// The grid cells covering finite bounds [min - reach_below, max], clamped far
// inside int32. Multiplying by the inverse cell size keeps coordinates monotone,
// so filing and queries agree.
[[nodiscard]] std::pair<GridCell, GridCell> grid_cells(Vector3 min,
                                                       Vector3 max,
                                                       double reach_below,
                                                       double inverse_cell_size) noexcept {
    constexpr double kFar = 1.0e9;
    const auto coord      = [&](double value) {
        return static_cast<std::int64_t>(std::floor(std::clamp(value * inverse_cell_size, -kFar, kFar)));
    };
    return {GridCell{coord(static_cast<double>(min.x) - reach_below), coord(static_cast<double>(min.y) - reach_below),
                     coord(static_cast<double>(min.z) - reach_below)},
            GridCell{coord(max.x), coord(max.y), coord(max.z)}};
}

// Each span can reach 2e9, so the product is taken in double to avoid overflow.
[[nodiscard]] double cell_count(const GridCell& lo, const GridCell& hi) noexcept {
    return static_cast<double>(hi[0] - lo[0] + 1) * static_cast<double>(hi[1] - lo[1] + 1) *
           static_cast<double>(hi[2] - lo[2] + 1);
}

template <typename Visit>
void for_each_cell(const GridCell& lo, const GridCell& hi, const Visit& visit) {
    for (auto x = lo[0]; x <= hi[0]; ++x) {
        for (auto y = lo[1]; y <= hi[1]; ++y) {
            for (auto z = lo[2]; z <= hi[2]; ++z) {
                visit(x, y, z);
            }
        }
    }
}

template <typename Member>
[[nodiscard]] bool held_by(const Member& member, std::uint32_t owners) noexcept {
    return member.entity != entt::null && (member.owners & owners) != 0;
}
}  // namespace

std::uint64_t binding_index_epoch() noexcept {
    return binding_index_epoch_storage();
}

void advance_binding_index_epoch() noexcept {
    ++binding_index_epoch_storage();
    BindingIndexTracker::forget_all_pending();
}

void BindingIndexTracker::link() noexcept {
    auto& first = first_binding_index_tracker();
    next_       = first;
    if (first != nullptr) {
        first->previous_ = this;
    }
    first = this;
}

void BindingIndexTracker::unlink() noexcept {
    if (previous_ != nullptr) {
        previous_->next_ = next_;
    } else {
        first_binding_index_tracker() = next_;
    }
    if (next_ != nullptr) {
        next_->previous_ = previous_;
    }
}

void BindingIndexTracker::forget_all_pending() noexcept {
    for (auto* tracker = first_binding_index_tracker(); tracker != nullptr; tracker = tracker->next_) {
        tracker->pending_ = std::vector<entt::entity>{};
    }
}

void StaticGrid3D::clear(float cell_size) {
    size_pending_ = !std::isfinite(cell_size) || cell_size <= 0.0F;
    set_cell_size(size_pending_ ? 1.0F : std::max(cell_size, kMinGridCellSize) * kCellSlack);
    members_.clear();
    merged_ = 0;
    live_   = 0;
    dead_   = 0;
    slots_.clear();
    conflicts_.clear();
    offsets_.clear();
    filed_.clear();
    aside_.clear();
}

std::uint32_t StaticGrid3D::find(entt::entity entity) const noexcept {
    const auto slot = slots_.get(entity);
    if (slot != SparseSlots::kNone && members_[slot].entity == entity) {
        return slot;
    }
    const auto conflict = std::ranges::find(conflicts_, entity, [&](std::uint32_t at) { return members_[at].entity; });
    return conflict == conflicts_.end() ? SparseSlots::kNone : *conflict;
}

void StaticGrid3D::set_cell_size(float cell_size) noexcept {
    cell_size_    = cell_size;
    inverse_cell_ = 1.0 / static_cast<double>(cell_size_);
}

void StaticGrid3D::file_slot(std::uint32_t slot) {
    const auto entity = members_[slot].entity;
    if (const auto taken = slots_.get(entity); taken != SparseSlots::kNone && members_[taken].entity != entt::null) {
        conflicts_.push_back(slot);
    } else {
        slots_.set(entity, slot);
    }
}

void StaticGrid3D::drop(std::uint32_t slot) {
    const auto entity = members_[slot].entity;
    if (slots_.get(entity) == slot) {
        slots_.erase(entity);
        const auto same_index = std::ranges::find(conflicts_, entt::to_entity(entity), [&](std::uint32_t at) {
            return entt::to_entity(members_[at].entity);
        });
        if (same_index != conflicts_.end()) {
            slots_.set(members_[*same_index].entity, *same_index);
            conflicts_.erase(same_index);
        }
    } else {
        std::erase(conflicts_, slot);
    }
    members_[slot].entity = entt::null;
    --live_;
    ++dead_;
}

bool StaticGrid3D::insert(entt::entity entity, Vector3 min, Vector3 max, std::size_t owner) {
    const auto bit  = owner_mask(owner);
    auto owners     = bit;
    bool had        = false;
    if (const auto slot = find(entity); slot != SparseSlots::kNone) {
        auto& member = members_[slot];
        had          = (member.owners & bit) != 0;
        if (same_bounds(member.min, member.max, min, max)) {
            member.owners |= bit;
            return !had;
        }
        owners |= member.owners;
        drop(slot);
    }
    const auto slot = static_cast<std::uint32_t>(members_.size());
    members_.push_back(Member{.entity = entity, .owners = owners, .min = min, .max = max});
    file_slot(slot);
    ++live_;
    return !had;
}

bool StaticGrid3D::remove(entt::entity entity, std::size_t owner) {
    const auto slot = find(entity);
    const auto bit  = owner_mask(owner);
    if (slot == SparseSlots::kNone || (members_[slot].owners & bit) == 0) {
        return false;
    }
    members_[slot].owners &= ~bit;
    if (members_[slot].owners == 0) {
        drop(slot);
    }
    return true;
}

bool StaticGrid3D::merge_due() const noexcept {
    if (size_pending_) {
        return live_ > 0;
    }
    return members_.size() - merged_ > kGridSideListMax || dead_ > std::max(kGridSideListMax, live_ / 8);
}

void StaticGrid3D::choose_cell_size() {
    std::vector<float> extents;
    extents.reserve(members_.size());
    for (const auto& member : members_) {
        const float extent = box_extent(
            Vector3{.x = member.max.x - member.min.x, .y = member.max.y - member.min.y, .z = member.max.z - member.min.z});
        if (finite_bounds(member.min, member.max) && extent > 0.0F) {
            extents.push_back(extent);
        }
    }
    float chosen = 1.0F;
    if (!extents.empty()) {
        const auto middle = extents.begin() + static_cast<std::ptrdiff_t>(extents.size() / 2);
        std::ranges::nth_element(extents, middle);
        chosen = *middle;
    }
    set_cell_size((std::isfinite(chosen) ? std::max(chosen, kMinGridCellSize) : 1.0F) * kCellSlack);
    size_pending_ = false;
}

template <typename Visit>
bool StaticGrid3D::for_each_filing(const Member& member, const Visit& visit) const {
    if (!finite_bounds(member.min, member.max)) {
        return false;
    }
    const auto size     = static_cast<double>(cell_size_);
    const auto [lo, hi] = grid_cells(member.min, member.max, 0.0, inverse_cell_);
    const auto fits  = [&](float min, float max) { return static_cast<double>(max) - static_cast<double>(min) <= size; };
    if (fits(member.min.x, member.max.x) && fits(member.min.y, member.max.y) && fits(member.min.z, member.max.z)) {
        visit(lo[0], lo[1], lo[2]);
        return true;
    }
    if (cell_count(lo, hi) > static_cast<double>(kGridCellsPerMemberLimit)) {
        return false;
    }
    for_each_cell(lo, hi, visit);
    return true;
}

std::size_t StaticGrid3D::bucket_of(std::int64_t x, std::int64_t y, std::int64_t z) const noexcept {
    auto hash = static_cast<std::uint64_t>(x) * 0x9E3779B97F4A7C15ULL;
    hash ^= static_cast<std::uint64_t>(y) * 0xC2B2AE3D27D4EB4FULL;
    hash ^= static_cast<std::uint64_t>(z) * 0x165667B19E3779F9ULL;
    hash ^= hash >> 32U;
    return static_cast<std::size_t>(hash) & (offsets_.size() - 2);
}

void StaticGrid3D::merge() {
    // Sized for the side list that may pile up before the next merge.
    std::vector<Member> live;
    live.reserve(live_ + kGridSideListMax + 1);
    std::ranges::copy_if(members_, std::back_inserter(live),
                         [](const Member& member) { return member.entity != entt::null; });
    members_.swap(live);
    slots_.clear();
    conflicts_.clear();
    for (std::uint32_t slot = 0; slot < members_.size(); ++slot) {
        file_slot(slot);
    }
    merged_ = members_.size();
    dead_   = 0;
    if (size_pending_) {
        choose_cell_size();
    }
    aside_.clear();
    offsets_.assign(std::max<std::size_t>(16, std::bit_ceil(std::max<std::size_t>(1, members_.size() / 2))) + 1, 0);
    // Each filing's bucket, computed once; ends[slot] is one past the member's last filing.
    std::vector<std::uint32_t> buckets;
    std::vector<std::uint32_t> ends(members_.size());
    buckets.reserve(members_.size());
    for (std::uint32_t slot = 0; slot < members_.size(); ++slot) {
        if (!for_each_filing(members_[slot], [&](std::int64_t x, std::int64_t y, std::int64_t z) {
                buckets.push_back(static_cast<std::uint32_t>(bucket_of(x, y, z)));
                ++offsets_[buckets.back() + 1];
            })) {
            aside_.push_back(slot);
        }
        ends[slot] = static_cast<std::uint32_t>(buckets.size());
    }
    std::partial_sum(offsets_.begin(), offsets_.end(), offsets_.begin());
    filed_.resize(buckets.size());
    filed_.shrink_to_fit();
    aside_.shrink_to_fit();
    std::vector<std::uint32_t> cursor(offsets_.begin(), offsets_.end() - 1);
    std::size_t at = 0;
    for (std::uint32_t slot = 0; slot < members_.size(); ++slot) {
        for (; at < ends[slot]; ++at) {
            filed_[cursor[buckets[at]]++] = slot;
        }
    }
}

void StaticGrid3D::scan_cells(Vector3 min, Vector3 max, std::uint32_t owners, std::vector<entt::entity>& out) const {
    if (offsets_.empty()) {
        return;
    }
    const auto [lo, hi] = grid_cells(min, max, static_cast<double>(cell_size_), inverse_cell_);
    const auto take     = [&](const Member& member) {
        if (held_by(member, owners) && proxy_bounds_overlap(min, max, member.min, member.max)) {
            out.push_back(member.entity);
        }
    };
    // A query wider than the filed members is cheaper as one pass over them.
    if (cell_count(lo, hi) > static_cast<double>(merged_)) {
        std::for_each(members_.begin(), members_.begin() + static_cast<std::ptrdiff_t>(merged_), take);
        return;
    }
    for_each_cell(lo, hi, [&](std::int64_t x, std::int64_t y, std::int64_t z) {
        const auto bucket = bucket_of(x, y, z);
        for (auto at = offsets_[bucket]; at < offsets_[bucket + 1]; ++at) {
            take(members_[filed_[at]]);
        }
    });
}

void StaticGrid3D::query(Vector3 min, Vector3 max, std::vector<entt::entity>& out, std::uint32_t owners) {
    if (merge_due()) {
        merge();
    }
    const bool finite      = finite_bounds(min, max);
    const auto offer       = [&](const Member& member) {
        if (held_by(member, owners) && (!finite || !finite_bounds(member.min, member.max) ||
                                        proxy_bounds_overlap(min, max, member.min, member.max))) {
            out.push_back(member.entity);
        }
    };
    if (!finite) {
        std::ranges::for_each(members_, offer);
    } else {
        for (const auto slot : aside_) {
            offer(members_[slot]);
        }
        scan_cells(min, max, owners, out);
        std::for_each(members_.begin() + static_cast<std::ptrdiff_t>(merged_), members_.end(), offer);
    }
}

void SapBroadPhase2D::sync(std::span<const ProxyAabb2D> proxies) {
    sap_sync(sap_bounds<2>(proxies), small_domain_threshold_, primary_axis_, candidates_);
}

std::span<const SapCandidatePair> SapBroadPhase2D::candidate_pairs() const noexcept {
    return candidates_;
}

int SapBroadPhase2D::primary_axis_for_testing() const noexcept {
    return primary_axis_;
}

void SapBroadPhase2D::set_small_domain_threshold_for_testing(std::size_t threshold) noexcept {
    small_domain_threshold_ = threshold;
}

void SapBroadPhase3D::sync(std::span<const ProxyAabb3D> proxies) {
    sap_sync(sap_bounds<3>(proxies), small_domain_threshold_, primary_axis_, candidates_);
}

std::span<const SapCandidatePair> SapBroadPhase3D::candidate_pairs() const noexcept {
    return candidates_;
}

int SapBroadPhase3D::primary_axis_for_testing() const noexcept {
    return primary_axis_;
}

void SapBroadPhase3D::set_small_domain_threshold_for_testing(std::size_t threshold) noexcept {
    small_domain_threshold_ = threshold;
}

// ── Frame-local consumed input (editor input override) ────────────────────────

namespace {

std::unordered_set<int>& consumed_key_codes() noexcept try {
    static std::unordered_set<int> codes;
    return codes;
} catch (...) {
    std::terminate();
}

std::unordered_set<int>& consumed_mouse_codes() noexcept try {
    static std::unordered_set<int> codes;
    return codes;
} catch (...) {
    std::terminate();
}

}  // namespace

void reset_consumed_input() noexcept {
    consumed_key_codes().clear();
    consumed_mouse_codes().clear();
}

void mark_input_key_consumed(const int key) noexcept try {
    if (key != 0) {
        consumed_key_codes().insert(key);
    }
} catch (...) {
    std::terminate();
}

void mark_input_mouse_consumed(const int mouse_button) noexcept try {
    if (mouse_button >= 0) {
        consumed_mouse_codes().insert(mouse_button);
    }
} catch (...) {
    std::terminate();
}

bool is_input_key_consumed(const int key) noexcept {
    return consumed_key_codes().contains(key);
}

bool is_input_mouse_consumed(const int mouse_button) noexcept {
    return consumed_mouse_codes().contains(mouse_button);
}

// ── Active camera state ───────────────────────────────────────────────────────

void set_active_camera_2d(Camera2D cam) noexcept {
    active_camera_2d_storage() = cam;
}

Camera2D get_active_camera_2d() noexcept {
    return active_camera_2d_storage();
}

void set_active_camera_3d(Camera3D cam) noexcept {
    active_camera_3d_storage() = cam;
}

Camera3D get_active_camera_3d() noexcept {
    return active_camera_3d_storage();
}

CameraBasis camera_basis(const Quat rotation) noexcept {
    namespace quat = cactus::runtime::stdlib::math::quat;
    namespace vec3 = cactus::runtime::stdlib::math::vec3;
    constexpr float kLevelEpsilon = 0.000001F;
    const Vector3 forward         = quat::forward(rotation);
    Vector3 side                  = vec3::cross(forward, Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F});
    if (vec3::length(side) < kLevelEpsilon) {
        side = quat::right(rotation);
    }
    const Vector3 right = vec3::normalize(side);
    return CameraBasis{.forward = forward, .right = right, .up = vec3::cross(right, forward)};
}

Camera3D camera_3d_from_pose(const Vector3 position,
                             const Quat rotation,
                             const float fov_y,
                             const bool orthographic,
                             const float ortho_height) noexcept {
    constexpr float kLeastOrthoHeight = 0.001F;
    const CameraBasis basis           = camera_basis(rotation);
    return Camera3D{
        .position   = position,
        .target     = Vector3Add(position, basis.forward),
        .up         = basis.up,
        .fovy       = orthographic ? std::max(ortho_height, kLeastOrthoHeight) : fov_y,
        .projection = orthographic ? CAMERA_ORTHOGRAPHIC : CAMERA_PERSPECTIVE,
    };
}

namespace {

Rectangle& active_viewport_rect_storage() noexcept {
    static Rectangle rect{};
    return rect;
}

// The pixel size of what the active viewport draws into.
std::pair<int, int> render_target_size() noexcept {
    if (auto* surface = viewport_target_storage().surface; surface != nullptr) {
        return {surface->back().texture.width, surface->back().texture.height};
    }
    return {cactus::runtime::raylib::rlGetFramebufferWidth(), cactus::runtime::raylib::rlGetFramebufferHeight()};
}

// Points GL at `rect`: its framebuffer pixels on screen, the whole picture in a surface.
void set_gl_viewport(const Rectangle rect) noexcept {
    const auto [width, height] = render_target_size();
    if (viewport_target_storage().surface != nullptr) {
        cactus::runtime::raylib::rlViewport(0, 0, width, height);
        return;
    }
    const float screen_width  = static_cast<float>(cactus::runtime::raylib::GetScreenWidth());
    const float screen_height = static_cast<float>(cactus::runtime::raylib::GetScreenHeight());
    const float scale_x       = screen_width > 0.0F ? static_cast<float>(width) / screen_width : 1.0F;
    const float scale_y       = screen_height > 0.0F ? static_cast<float>(height) / screen_height : 1.0F;
    cactus::runtime::raylib::rlViewport(static_cast<int>(rect.x * scale_x),
                                        static_cast<int>((screen_height - rect.y - rect.height) * scale_y),
                                        static_cast<int>(rect.width * scale_x),
                                        static_cast<int>(rect.height * scale_y));
}

}  // namespace

void set_active_viewport_rect(const Rectangle rect) noexcept {
    active_viewport_rect_storage() = rect;
}

Rectangle active_viewport_rect() noexcept {
    const Rectangle rect = active_viewport_rect_storage();
    if (rect.width > 0.0F && rect.height > 0.0F) {
        return rect;
    }
    return Rectangle{.x      = 0.0F,
                     .y      = 0.0F,
                     .width  = static_cast<float>(cactus::runtime::raylib::GetScreenWidth()),
                     .height = static_cast<float>(cactus::runtime::raylib::GetScreenHeight())};
}

Matrix viewport_projection(const Camera3D& camera, const Rectangle rect) noexcept {
    const double aspect = rect.height > 0.0F ? static_cast<double>(rect.width) / static_cast<double>(rect.height) : 1.0;
    if (camera.projection == CAMERA_ORTHOGRAPHIC) {
        const double top = static_cast<double>(camera.fovy) * 0.5;
        return MatrixOrtho(-top * aspect, top * aspect, -top, top, rlGetCullDistanceNear(), rlGetCullDistanceFar());
    }
    const double top    = rlGetCullDistanceNear() * std::tan(static_cast<double>(camera.fovy) * 0.5 * DEG2RAD);
    const double right  = top * aspect;
    return MatrixFrustum(-right, right, -top, top, rlGetCullDistanceNear(), rlGetCullDistanceFar());
}

void begin_mode_3d(const Camera3D& camera) noexcept {
    const Rectangle rect = active_viewport_rect();
    cactus::runtime::raylib::BeginMode3D(camera);
    set_gl_viewport(rect);
    cactus::runtime::raylib::rlSetMatrixProjection(viewport_projection(camera, rect));
}

void end_mode_3d() noexcept {
    cactus::runtime::raylib::EndMode3D();
    const auto [width, height] = render_target_size();
    cactus::runtime::raylib::rlViewport(0, 0, width, height);
}

Ray screen_to_world_ray(const Vector2 screen, const Camera3D& camera) noexcept {
    const Rectangle rect = active_viewport_rect();
    const Vector2 local{.x = screen.x - rect.x, .y = screen.y - rect.y};
    return GetScreenToWorldRayEx(local, camera, static_cast<int>(rect.width), static_cast<int>(rect.height));
}

void draw_shape_rectangle(const Vector2 position,
                          const Vector2 size,
                          const Vector2 origin,
                          const Vector2 scale,
                          const float rotation_rad,
                          const CactusColor color) noexcept {
    constexpr float kRadToDeg = 180.0F / std::numbers::pi_v<float>;
    cactus::runtime::raylib::DrawRectanglePro(
        Rectangle{.x = position.x, .y = position.y, .width = size.x * scale.x, .height = size.y * scale.y},
        Vector2{.x = origin.x * scale.x, .y = origin.y * scale.y},
        rotation_rad * kRadToDeg,
        color);
}

void draw_shape_circle(const Vector2 position,
                       const float diameter,
                       const Vector2 origin,
                       const Vector2 scale,
                       const CactusColor color) noexcept {
    const Vector2 center{.x = position.x - (origin.x * scale.x), .y = position.y - (origin.y * scale.y)};
    const float radius = diameter / 2.0F;
    if (scale.x == scale.y) {
        cactus::runtime::raylib::DrawCircleV(center, radius * scale.x, color);
        return;
    }
    cactus::runtime::raylib::DrawEllipseV(center, radius * scale.x, radius * scale.y, color);
}

Shader* ensure_drawing_rule_shader(DrawingRuleShaderState& state,
                                   [[maybe_unused]] const char* vertex_src,
                                   [[maybe_unused]] const char* fragment_src) {
    if (state.loaded) {
        return &state.shader;
    }
    if (state.attempted) {
        return nullptr;
    }
    state.attempted = true;
    // Headless tests have no GL context; they get a stand-in shader so the domain loop still runs.
#ifndef CACTUS_RAYLIB_FAKE
    if (!cactus::runtime::raylib::IsWindowReady()) {
        return nullptr;
    }
    state.shader = LoadShaderFromMemory(vertex_src, fragment_src);
    if (!IsShaderValid(state.shader)) {
        state.shader = {};
        return nullptr;
    }
#endif
    state.loaded = true;
    return &state.shader;
}

void begin_drawing_rule(DrawingRuleBatch& batch, [[maybe_unused]] const Shader& shader, bool world_space) noexcept {
    flush_viewport_queues();
    const Rectangle rect = active_viewport_rect();
    const Camera2D screen{.offset = {.x = rect.x, .y = rect.y}, .target = {}, .rotation = 0.0F, .zoom = 1.0F};
    cactus::runtime::raylib::BeginMode2D(world_space ? get_active_camera_2d() : screen);
    batch.rows       = 0;
    batch.draw_calls = 0;
#ifndef CACTUS_RAYLIB_FAKE
    // The fragment stage outputs cover and light premultiplied: one blend state draws both.
    BeginBlendMode(BLEND_ALPHA_PREMULTIPLY);
    rlEnableShader(shader.id);
    if (batch.mvp_location < 0) {
        batch.mvp_location = GetShaderLocation(shader, "mvp");
    }
    // rlgl sets mvp only for its own batch.
    rlSetUniformMatrix(batch.mvp_location, MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection()));
    // A vertex stage may mirror a quad, and the 2D camera flips y: no winding is the front one.
    rlDisableBackfaceCulling();
#endif
}

void end_drawing_rule(DrawingRuleBatch& batch) noexcept try {
#ifndef CACTUS_RAYLIB_FAKE
    rlDisableVertexArray();
    rlDisableShader();
    rlEnableBackfaceCulling();
    EndBlendMode();
#endif
    cactus::runtime::raylib::EndMode2D();
    auto& draws      = render_debug_state_storage().drawing_rule_draws;
    const auto found = std::ranges::find(draws, std::string_view(batch.rule), &RenderDebugState::DrawingRuleDraws::rule);
    auto& entry      = found != draws.end() ? *found : draws.emplace_back(RenderDebugState::DrawingRuleDraws{.rule = batch.rule});
    entry.rows += batch.rows;
    entry.draw_calls += batch.draw_calls;
} catch (...) {
    std::terminate();
}

namespace {

#ifndef CACTUS_RAYLIB_FAKE
constexpr int kQuadVertices = 6;
// Two triangles: corner xyz, then uv, matching the stage's corner/uv pairs.
constexpr int kQuadVertexFloats = 5;
constexpr std::array<float, static_cast<std::size_t>(kQuadVertices* kQuadVertexFloats)> kDrawingRuleQuad = {
    -1.0F, -1.0F, 0.0F, 0.0F, 0.0F,  //
    1.0F,  -1.0F, 0.0F, 1.0F, 0.0F,  //
    1.0F,  1.0F,  0.0F, 1.0F, 1.0F,  //
    -1.0F, -1.0F, 0.0F, 0.0F, 0.0F,  //
    1.0F,  1.0F,  0.0F, 1.0F, 1.0F,  //
    -1.0F, 1.0F,  0.0F, 0.0F, 1.0F,
};

constexpr unsigned int kGlInt = 0x1404;

// rlgl has no integer attribute call; glVertexAttribPointer would turn an int into a float.
using VertexAttribIPointer = void (*)(unsigned int, int, unsigned int, int, const void*);

VertexAttribIPointer vertex_attrib_ipointer() noexcept {
    static const auto pointer = std::bit_cast<VertexAttribIPointer>(rlGetProcAddress("glVertexAttribIPointer"));
    return pointer;
}

void ensure_drawing_rule_vao(DrawingRuleBatch& batch, std::span<const DrawingRuleAttribute> layout) noexcept {
    if (batch.vao != 0) {
        return;
    }
    constexpr int kStride = kQuadVertexFloats * static_cast<int>(sizeof(float));
    batch.vao             = rlLoadVertexArray();
    rlEnableVertexArray(batch.vao);
    batch.quad_buffer = rlLoadVertexBuffer(kDrawingRuleQuad.data(), static_cast<int>(sizeof(kDrawingRuleQuad)), false);
    rlSetVertexAttribute(RL_DEFAULT_SHADER_ATTRIB_LOCATION_POSITION, 3, RL_FLOAT, false, kStride, 0);
    rlEnableVertexAttribute(RL_DEFAULT_SHADER_ATTRIB_LOCATION_POSITION);
    rlSetVertexAttribute(
        RL_DEFAULT_SHADER_ATTRIB_LOCATION_TEXCOORD, 2, RL_FLOAT, false, kStride, 3 * static_cast<int>(sizeof(float)));
    rlEnableVertexAttribute(RL_DEFAULT_SHADER_ATTRIB_LOCATION_TEXCOORD);
    for (const auto& attribute : layout) {
        const auto location = static_cast<unsigned int>(attribute.location);
        rlEnableVertexAttribute(location);
        rlSetVertexAttributeDivisor(location, 1);
    }
    rlDisableVertexArray();
}

void point_drawing_rule_attributes(std::span<const DrawingRuleAttribute> layout, int stride, std::size_t first) noexcept {
    const auto base = static_cast<std::uintptr_t>(first) * static_cast<std::uintptr_t>(stride);
    for (const auto& attribute : layout) {
        const auto location = static_cast<unsigned int>(attribute.location);
        const auto offset   = base + static_cast<std::uintptr_t>(attribute.offset);
        if (attribute.integer) {
            vertex_attrib_ipointer()(location, attribute.components, kGlInt, stride, std::bit_cast<const void*>(offset));
            continue;
        }
        rlSetVertexAttribute(location, attribute.components, RL_FLOAT, false, stride, static_cast<int>(offset));
    }
}
#endif

}  // namespace

void upload_drawing_rule_rows(DrawingRuleBatch& batch,
                              std::span<const DrawingRuleAttribute> layout,
                              int stride,
                              [[maybe_unused]] const void* records,
                              [[maybe_unused]] std::size_t count) noexcept {
    batch.layout = layout;
    batch.stride = stride;
#ifndef CACTUS_RAYLIB_FAKE
    ensure_drawing_rule_vao(batch, layout);
    const std::size_t bytes = count * static_cast<std::size_t>(stride);
    if (layout.empty() || bytes == 0) {
        return;
    }
    rlEnableVertexArray(batch.vao);
    if (bytes > batch.row_bytes) {
        if (batch.row_buffer != 0) {
            rlUnloadVertexBuffer(batch.row_buffer);
        }
        batch.row_buffer = rlLoadVertexBuffer(records, static_cast<int>(bytes), true);
        batch.row_bytes  = bytes;
    } else {
        rlUpdateVertexBuffer(batch.row_buffer, records, static_cast<int>(bytes), 0);
    }
    rlDisableVertexArray();
#endif
}

void draw_drawing_rule_run(DrawingRuleBatch& batch, [[maybe_unused]] std::size_t first, std::size_t count) noexcept {
    if (count == 0) {
        return;
    }
    count_drawing_draw_call(count);
    batch.rows += static_cast<int>(count);
    ++batch.draw_calls;
#ifndef CACTUS_RAYLIB_FAKE
    rlEnableVertexArray(batch.vao);
    if (!batch.layout.empty()) {
        rlEnableVertexBuffer(batch.row_buffer);
        point_drawing_rule_attributes(batch.layout, batch.stride, first);
    }
    rlDrawVertexArrayInstanced(0, kQuadVertices, static_cast<int>(count));
#endif
}

int drawing_rule_uniform_location([[maybe_unused]] const Shader& shader, [[maybe_unused]] const char* name) noexcept {
#ifdef CACTUS_RAYLIB_FAKE
    // raylib's SetShaderValue ignores location -1, so headless uploads never reach GL.
    return -1;
#else
    return GetShaderLocation(shader, name);
#endif
}

void set_drawing_rule_uniform(const Shader& shader, int location, float value) noexcept {
    count_drawing_uniform();
    SetShaderValue(shader, location, &value, SHADER_UNIFORM_FLOAT);
}

void set_drawing_rule_uniform(const Shader& shader, int location, int value) noexcept {
    count_drawing_uniform();
    SetShaderValue(shader, location, &value, SHADER_UNIFORM_INT);
}

void set_drawing_rule_uniform(const Shader& shader, int location, bool value) noexcept {
    count_drawing_uniform();
    const int flag = value ? 1 : 0;
    SetShaderValue(shader, location, &flag, SHADER_UNIFORM_INT);
}

void set_drawing_rule_uniform(const Shader& shader, int location, Vector2 value) noexcept {
    count_drawing_uniform();
    const std::array<float, 2> components = {value.x, value.y};
    SetShaderValue(shader, location, components.data(), SHADER_UNIFORM_VEC2);
}

void set_drawing_rule_uniform(const Shader& shader, int location, Vector3 value) noexcept {
    count_drawing_uniform();
    const std::array<float, 3> components = {value.x, value.y, value.z};
    SetShaderValue(shader, location, components.data(), SHADER_UNIFORM_VEC3);
}

void set_drawing_rule_uniform(const Shader& shader, int location, CactusColor value) noexcept {
    count_drawing_uniform();
    const std::array<float, 4> components = {value.r, value.g, value.b, value.a};
    SetShaderValue(shader, location, components.data(), SHADER_UNIFORM_VEC4);
}

namespace {

struct DeferredDrawingRule {
    entt::registry* registry = nullptr;
    DrawingRuleFunction draw = nullptr;
    Camera2D camera{};
    Rectangle viewport{};
};

std::vector<DeferredDrawingRule>& deferred_drawing_rules() noexcept {
    static std::vector<DeferredDrawingRule> deferred;
    return deferred;
}

}  // namespace

void defer_drawing_rule(entt::registry& registry, DrawingRuleFunction draw) noexcept try {
    if (viewport_target_storage().surface != nullptr) {
        draw(registry);
        return;
    }
    deferred_drawing_rules().push_back(DeferredDrawingRule{
        .registry = &registry, .draw = draw, .camera = get_active_camera_2d(), .viewport = active_viewport_rect_storage()});
} catch (...) {
    // Out of memory: the overlay is skipped this frame.
}

static void run_deferred_drawing_rules() noexcept {
    for (const auto& deferred : deferred_drawing_rules()) {
        set_active_camera_2d(deferred.camera);
        set_active_viewport_rect(deferred.viewport);
        const bool clipped = deferred.viewport.width > 0.0F && deferred.viewport.height > 0.0F;
        if (clipped) {
            cactus::runtime::raylib::BeginScissorMode(static_cast<int>(deferred.viewport.x),
                                                      static_cast<int>(deferred.viewport.y),
                                                      static_cast<int>(deferred.viewport.width),
                                                      static_cast<int>(deferred.viewport.height));
        }
        deferred.draw(*deferred.registry);
        if (clipped) {
            cactus::runtime::raylib::EndScissorMode();
        }
    }
    deferred_drawing_rules().clear();
}

namespace {

// Above the units rlgl binds for its own batches (1 + RL_DEFAULT_BATCH_MAX_TEXTURE_UNITS): its draws never rebind ours.
constexpr int kFirstDrawingRuleTextureUnit = 8;

unsigned int transparent_texture_id() noexcept {
    auto& storage = transparent_texture_storage();
#ifndef CACTUS_RAYLIB_FAKE
    if (!storage.loaded && cactus::runtime::raylib::IsWindowReady()) {
        Image image     = GenImageColor(1, 1, BLANK);
        storage.texture = LoadTextureFromImage(image);
        storage.loaded  = true;
        UnloadImage(image);
    }
#endif
    return storage.texture.id;
}

unsigned int drawing_rule_texture_id(AssetHandle handle) noexcept try {
    const auto resolved = shared_asset_registry().resolve(AssetKind::Texture, handle);
    if (!resolved.ready()) {
        if (diagnosed_missing_drawing_textures().insert(handle).second) {
            note_missing_asset();
        }
        return transparent_texture_id();
    }
    const Texture2D* texture = ensure_texture_resource(resolved.runtime_id);
    if (texture == nullptr || textures()[resolved.runtime_id].fallback) {
        return transparent_texture_id();
    }
    return texture->id;
} catch (...) {
    std::terminate();
}

void enable_drawing_rule_texture(DrawingRuleTexture& texture, [[maybe_unused]] const unsigned int id) noexcept {
    texture.bound = true;
    count_drawing_texture();
#ifndef CACTUS_RAYLIB_FAKE
    rlActiveTextureSlot(texture.unit);
    rlEnableTexture(id);
    rlActiveTextureSlot(0);
#endif
}

}  // namespace

int drawing_rule_texture_unit([[maybe_unused]] const Shader& shader,
                              [[maybe_unused]] const char* name,
                              const int slot) noexcept {
    const int unit = kFirstDrawingRuleTextureUnit + slot;
#ifndef CACTUS_RAYLIB_FAKE
    SetShaderValue(shader, GetShaderLocation(shader, name), &unit, SHADER_UNIFORM_INT);
#endif
    return unit;
}

void bind_drawing_rule_texture(DrawingRuleTexture& texture, const AssetHandle handle) noexcept {
    if (texture.bound && texture.handle == handle) {
        return;
    }
    texture.handle = handle;
    enable_drawing_rule_texture(texture, drawing_rule_texture_id(handle));
}

// ── Viewport surfaces ─────────────────────────────────────────────────────────

namespace {

std::unordered_map<entt::entity, SurfacePictures>& viewport_surfaces() noexcept {
    static std::unordered_map<entt::entity, SurfacePictures> surfaces;
    return surfaces;
}

RenderTexture2D load_surface_picture(const int width, const int height) noexcept {
#ifdef CACTUS_RAYLIB_FAKE
    // Headless builds have no GL: a picture is only its size and a distinct id.
    static unsigned int next_id = 0;
    ++next_id;
    return RenderTexture2D{.id      = next_id,
                           .texture = {.id = next_id, .width = width, .height = height, .mipmaps = 1, .format = 0},
                           .depth   = {}};
#else
    if (!cactus::runtime::raylib::IsWindowReady()) {
        return {};
    }
    const RenderTexture2D picture = LoadRenderTexture(width, height);
    SetTextureFilter(picture.texture, TEXTURE_FILTER_BILINEAR);
    SetTextureWrap(picture.texture, TEXTURE_WRAP_CLAMP);
    return picture;
#endif
}

void unload_surface_pictures(SurfacePictures& entry) noexcept {
#ifndef CACTUS_RAYLIB_FAKE
    for (const auto& picture : entry.pictures) {
        if (picture.id != 0) {
            UnloadRenderTexture(picture);
        }
    }
#endif
    entry.pictures = {};
}

SurfacePictures* find_surface(const entt::entity viewport) noexcept {
    const auto found = viewport_surfaces().find(viewport);
    return found == viewport_surfaces().end() || found->second.pictures[0].id == 0 ? nullptr : &found->second;
}

// A picture's texture is stored bottom row first, so it is copied with a flipped source.
void copy_picture(const RenderTexture2D& from) noexcept {
    const auto width  = static_cast<float>(from.texture.width);
    const auto height = static_cast<float>(from.texture.height);
#ifndef CACTUS_RAYLIB_FAKE
    rlSetBlendFactors(RL_ONE, RL_ZERO, RL_FUNC_ADD);
    BeginBlendMode(BLEND_CUSTOM);
#endif
    cactus::runtime::raylib::DrawTexturePro(from.texture,
                                            Rectangle{.x = 0.0F, .y = 0.0F, .width = width, .height = -height},
                                            Rectangle{.x = 0.0F, .y = 0.0F, .width = width, .height = height},
                                            Vector2{},
                                            0.0F,
                                            CactusColor{.r = 1.0F, .g = 1.0F, .b = 1.0F, .a = 1.0F});
#ifndef CACTUS_RAYLIB_FAKE
    EndBlendMode();
#endif
}

// Maps the screen pixels of `rect` onto the whole picture being drawn.
void project_onto_surface(const Rectangle& rect) noexcept {
    cactus::runtime::raylib::rlSetMatrixProjection(
        MatrixOrtho(rect.x, rect.x + rect.width, rect.y + rect.height, rect.y, 0.0, 1.0));
}

}  // namespace

void keep_viewport_surface(const entt::entity viewport,
                           const Rectangle rect,
                           const float scale,
                           const CactusColor clear_color) noexcept try {
    const auto side   = [&](float pixels) { return std::max(1, static_cast<int>(std::lround(pixels * scale))); };
    const int width   = side(rect.width);
    const int height  = side(rect.height);
    auto& entry       = viewport_surfaces()[viewport];
    entry.kept        = true;
    const auto& first = entry.pictures[0];
    if (first.id != 0 && first.texture.width == width && first.texture.height == height) {
        return;
    }
    unload_surface_pictures(entry);
    entry.pictures = {load_surface_picture(width, height), load_surface_picture(width, height)};
    entry.front    = 0;
    if (entry.pictures[0].id == 0) {
        return;
    }
    // Before the viewport's first frame, its last completed picture is its clear color.
    cactus::runtime::raylib::BeginTextureMode(entry.pictures[0]);
    cactus::runtime::raylib::ClearBackground(clear_color);
    cactus::runtime::raylib::EndTextureMode();
} catch (...) {
    std::terminate();
}

void release_unkept_viewport_surfaces() noexcept {
    std::erase_if(viewport_surfaces(), [](auto& entry) {
        if (!entry.second.kept) {
            unload_surface_pictures(entry.second);
            return true;
        }
        entry.second.kept = false;
        return false;
    });
}

static void release_viewport_surfaces() noexcept {
    for (auto& [viewport, entry] : viewport_surfaces()) {
        unload_surface_pictures(entry);
    }
    viewport_surfaces().clear();
    viewport_target_storage() = {};
}

bool begin_viewport_draw(const entt::entity viewport,
                         const Rectangle rect,
                         const bool clear,
                         const CactusColor clear_color,
                         const bool surface) noexcept {
    set_active_viewport_rect(rect);
    auto& target = viewport_target_storage();
    target       = {.surface = surface ? find_surface(viewport) : nullptr, .rect = rect};
    if (!surface) {
        cactus::runtime::raylib::BeginScissorMode(static_cast<int>(rect.x),
                                                  static_cast<int>(rect.y),
                                                  static_cast<int>(rect.width),
                                                  static_cast<int>(rect.height));
        if (clear) {
            cactus::runtime::raylib::ClearBackground(clear_color);
        }
        return true;
    }
    if (target.surface == nullptr) {
        return false;
    }
    cactus::runtime::raylib::BeginTextureMode(target.surface->back());
    if (clear) {
        cactus::runtime::raylib::ClearBackground(clear_color);
    } else {
        copy_picture(target.surface->pictures[target.surface->front]);
    }
    project_onto_surface(rect);
    return true;
}

void end_viewport_draw() noexcept {
    flush_viewport_3d();
    auto& target = viewport_target_storage();
    if (target.surface == nullptr) {
        cactus::runtime::raylib::EndScissorMode();
        return;
    }
    cactus::runtime::raylib::EndTextureMode();
    target.surface->front = 1 - target.surface->front;
    target                = {};
}

static void resume_viewport_target() noexcept {
    if (const auto& target = viewport_target_storage(); target.surface != nullptr) {
        cactus::runtime::raylib::BeginTextureMode(target.surface->back());
        project_onto_surface(target.rect);
    }
}

Texture2D viewport_surface_picture(const entt::entity viewport) noexcept {
    const auto* entry = find_surface(viewport);
    return entry == nullptr ? Texture2D{} : entry->pictures[entry->front].texture;
}

void bind_drawing_rule_surface(DrawingRuleTexture& texture, const entt::entity viewport) noexcept {
    const Texture2D picture = viewport_surface_picture(viewport);
    const unsigned int id   = picture.id != 0 ? picture.id : transparent_texture_id();
    if (texture.bound && texture.id == id) {
        return;
    }
    texture.id = id;
    enable_drawing_rule_texture(texture, id);
}

// ── Editor extern func implementations (std.editor) ──────────────────────────

void register_editor_hit_test_impl(EditorHitTestImpl fn) noexcept {
    hit_test_impl_storage() = std::move(fn);
}

void register_editor_spawn_impl(EditorSpawnImpl fn) noexcept {
    spawn_impl_storage() = std::move(fn);
}

void register_editor_raycast_impl(EditorRaycastImpl fn) noexcept {
    raycast_impl_storage() = std::move(fn);
}

void register_editor_active_mode_impl(EditorActiveModeImpl fn) noexcept {
    active_mode_impl_storage() = std::move(fn);
}

void register_editor_is_active_impl(EditorIsActiveImpl fn) noexcept {
    is_active_impl_storage() = std::move(fn);
}

entt::entity editor_spawn_template(entt::registry& registry,
                                   const std::string& template_name,
                                   Vector2 position_2d,
                                   Vector3 position_3d) noexcept {
    if (spawn_impl_storage()) {
        return spawn_impl_storage()(registry, template_name, position_2d, position_3d);
    }
    return entt::entity{entt::null};
}

entt::entity editor_hit_test_2d(entt::registry& registry, Vector2 screen_pos, int mask) noexcept {
    const Vector2 world_pos = editor_screen_to_world_2d(screen_pos);
    if (hit_test_impl_storage()) {
        return hit_test_impl_storage()(registry, world_pos, mask);
    }
    return entt::entity{entt::null};
}

entt::entity editor_raycast_3d(entt::registry& registry, Vector2 screen_pos, int mask) noexcept {
    if (raycast_impl_storage()) {
        const Ray ray = screen_to_world_ray(screen_pos, get_active_camera_3d());
        return raycast_impl_storage()(registry, ray, mask);
    }
    return entt::entity{entt::null};
}

void register_pointer_window_candidates_impl(PointerCandidatesImpl fn) noexcept {
    pointer_window_candidates_impl_storage() = std::move(fn);
}

void register_pointer_world_candidates_impl(PointerCandidatesImpl fn) noexcept {
    pointer_world_candidates_impl_storage() = std::move(fn);
}

entt::entity pointer_top_target(entt::registry& registry) noexcept try {
    const Vector2 pointer_position = cactus::runtime::raylib::GetMousePosition();
    std::vector<PointerCandidate> ordered;
    if (pointer_window_candidates_impl_storage()) {
        auto window = pointer_window_candidates_impl_storage()(registry, pointer_position);
        ordered.insert(ordered.end(), window.begin(), window.end());
    }
    if (pointer_world_candidates_impl_storage()) {
        auto world = pointer_world_candidates_impl_storage()(registry, pointer_position);
        ordered.insert(ordered.end(), world.begin(), world.end());
    }
    return resolve_pointer_target(ordered);
} catch (...) {
    std::terminate();
}

void reset_pointer_router_state() noexcept {
    pointer_hovered_entity_storage()  = entt::entity{entt::null};
    pointer_captured_entity_storage() = entt::entity{entt::null};
}

PointerFrameTransitions compute_pointer_frame_transitions(entt::registry& registry) noexcept {
    PointerFrameTransitions result;

    // Stale-safe: an entity destroyed since it was hovered/captured is
    // cleared silently before this frame's decisions — no event is ever
    // constructed for a dead entity (spec.md "routing safely clears its
    // stored hover handle"/"the capture is cleared safely").
    auto& hovered  = pointer_hovered_entity_storage();
    auto& captured = pointer_captured_entity_storage();
    if (hovered != entt::entity{entt::null} && !registry.valid(hovered)) {
        hovered = entt::entity{entt::null};
    }
    if (captured != entt::entity{entt::null} && !registry.valid(captured)) {
        captured = entt::entity{entt::null};
    }

    const entt::entity top = pointer_top_target(registry);
    result.top             = top;

    if (top != hovered) {
        result.hover_changed = true;
        result.leave_target  = hovered;
        result.enter_target  = top;
        hovered              = top;
    }

    const bool pressed_now  = cactus::runtime::raylib::IsMouseButtonPressed(kPointerPrimaryMouseButton);
    const bool released_now = cactus::runtime::raylib::IsMouseButtonReleased(kPointerPrimaryMouseButton);

    if (pressed_now && captured == entt::entity{entt::null}) {
        // A miss (top == null) leaves the logical action unconsumed
        // (spec.md "Miss leaves gameplay input available").
        if (top != entt::entity{entt::null}) {
            captured                      = top;
            result.press_occurred         = true;
            result.press_target           = top;
            result.should_consume_primary = true;
        }
    } else if (captured != entt::entity{entt::null}) {
        // An active capture consumes every frame it's held, not only its
        // press/release edges (spec.md "owns an active primary capture").
        result.should_consume_primary = true;
    }

    if (released_now && captured != entt::entity{entt::null}) {
        result.release_occurred       = true;
        result.release_target         = captured;
        result.release_is_click       = (top == captured);
        result.should_consume_primary = true;
        captured                      = entt::entity{entt::null};
    }

    return result;
}

int editor_active_mode(entt::registry& registry) noexcept {
    if (active_mode_impl_storage()) {
        return active_mode_impl_storage()(registry);
    }
    return 0;
}

bool editor_is_active(entt::registry& registry) noexcept {
    if (is_active_impl_storage()) {
        return is_active_impl_storage()(registry);
    }
    return false;
}

Vector2 editor_screen_size() noexcept {
    return Vector2{.x = static_cast<float>(cactus::runtime::raylib::GetScreenWidth()),
                   .y = static_cast<float>(cactus::runtime::raylib::GetScreenHeight())};
}

// ── Standard UI metric fact bridges (std.ui window_size/text_size/texture_size) ─
// Design decision #10: the backend owns platform facts (window bounds, font,
// and texture metrics), not authored Cactus. Each returns a safe deterministic
// fallback instead of touching platform state that may not exist yet (no
// window, no GPU context) — see design.md's "safe fallback values" phrasing.

Vector2 ui_window_size() noexcept {
    if (!cactus::runtime::raylib::IsWindowReady()) {
        return Vector2{.x = 0.0F, .y = 0.0F};
    }
    return Vector2{.x = static_cast<float>(cactus::runtime::raylib::GetScreenWidth()),
                   .y = static_cast<float>(cactus::runtime::raylib::GetScreenHeight())};
}

Vector2 ui_text_size(const std::string& value, const int font_size) noexcept {
    const float safe_font_size = font_size > 0 ? static_cast<float>(font_size) : 1.0F;
    if (!cactus::runtime::raylib::IsWindowReady()) {
        // No default font exists yet (it loads during window init); fall back
        // to the same deterministic approximation the fake uses once ready
        // (see raylib_io.hpp) rather than measuring against an empty Font.
        return Vector2{.x = static_cast<float>(value.size()) * safe_font_size * 0.5F, .y = safe_font_size};
    }
    return cactus::runtime::raylib::MeasureTextEx(GetFontDefault(), value.c_str(), safe_font_size, 1.0F);
}

// The decoded file's size, or the fallback checkerboard's for a texture that
// failed to load; zero for an unregistered handle.
Vector2 ui_texture_size(const AssetHandle texture) noexcept try {
    const auto resolved = shared_asset_registry().resolve(AssetKind::Texture, texture);
    if (!resolved.ready()) {
        return Vector2{.x = 0.0F, .y = 0.0F};
    }
    const auto& entry = probe_texture(resolved.runtime_id);
    return Vector2{.x = static_cast<float>(entry.width), .y = static_cast<float>(entry.height)};
} catch (...) {
    std::terminate();
}

namespace {
constexpr int kImageFitContain = 1;
constexpr int kImageFitCover   = 2;
constexpr int kTextAlignCenter = 1;
constexpr int kTextAlignEnd    = 2;
}  // namespace

ImageDrawRects compute_image_draw_rects(const int fit,
                                        const Vector2 dest_position,
                                        const Vector2 dest_size,
                                        const Vector2 texture_size,
                                        const int frame_index,
                                        const int frame_count) noexcept {
    const int safe_frame_count = frame_count > 0 ? frame_count : 1;
    const int safe_frame       = ((frame_index % safe_frame_count) + safe_frame_count) % safe_frame_count;
    const float frame_width    = texture_size.x / static_cast<float>(safe_frame_count);
    const float frame_height   = texture_size.y;
    const Rectangle frame_source{
        .x      = frame_width * static_cast<float>(safe_frame),
        .y      = 0.0F,
        .width  = frame_width,
        .height = frame_height,
    };
    const Rectangle full_dest{.x = dest_position.x, .y = dest_position.y, .width = dest_size.x, .height = dest_size.y};

    const bool has_extent = frame_width > 0.0F && frame_height > 0.0F && dest_size.x > 0.0F && dest_size.y > 0.0F;

    if (fit == kImageFitContain && has_extent) {
        const float scale = std::min(dest_size.x / frame_width, dest_size.y / frame_height);
        const Vector2 drawn_size{.x = frame_width * scale, .y = frame_height * scale};
        const Rectangle centered_dest{
            .x      = dest_position.x + ((dest_size.x - drawn_size.x) / 2.0F),
            .y      = dest_position.y + ((dest_size.y - drawn_size.y) / 2.0F),
            .width  = drawn_size.x,
            .height = drawn_size.y,
        };
        return ImageDrawRects{.source = frame_source, .dest = centered_dest};
    }

    if (fit == kImageFitCover && has_extent) {
        const float scale = std::max(dest_size.x / frame_width, dest_size.y / frame_height);
        const Vector2 crop_size{.x = dest_size.x / scale, .y = dest_size.y / scale};
        const Rectangle cropped_source{
            .x      = frame_source.x + ((frame_width - crop_size.x) / 2.0F),
            .y      = frame_source.y + ((frame_height - crop_size.y) / 2.0F),
            .width  = crop_size.x,
            .height = crop_size.y,
        };
        return ImageDrawRects{.source = cropped_source, .dest = full_dest};
    }

    // Stretch, or a degenerate (zero-extent) texture/dest that fit math can't
    // meaningfully scale — draw the whole frame across the whole destination.
    return ImageDrawRects{.source = frame_source, .dest = full_dest};
}

namespace {

[[nodiscard]] CactusColor tint_with_opacity(const CactusColor color, const float opacity) noexcept {
    return color_from_components(color.r, color.g, color.b, color.a * opacity);
}

void draw_ui_label(const std::string& text,
                   const int font_size,
                   const CactusColor color,
                   const Rectangle bounds,
                   const int align) noexcept {
    if (text.empty()) {
        return;
    }
    const float safe_font_size = font_size > 0 ? static_cast<float>(font_size) : 1.0F;
    const Vector2 measured     = ui_text_size(text, font_size);
    float x                    = bounds.x;
    if (align == kTextAlignCenter) {
        x = bounds.x + ((bounds.width - measured.x) / 2.0F);
    } else if (align == kTextAlignEnd) {
        x = bounds.x + bounds.width - measured.x;
    }
    const Vector2 position{.x = x, .y = bounds.y + ((bounds.height - measured.y) / 2.0F)};
    cactus::runtime::raylib::DrawTextEx(GetFontDefault(), text.c_str(), position, safe_font_size, 1.0F, color);
}

void draw_ui_image(const UiPrimitive& primitive, const Rectangle bounds, const float opacity) noexcept try {
    const auto resolved = shared_asset_registry().resolve(AssetKind::Texture, primitive.image_texture);
    if (!resolved.ready()) {
        return;
    }
    Texture2D* texture = ensure_texture_resource(resolved.runtime_id);
    if (texture == nullptr) {
        return;
    }
    const int frame_count = primitive.has_frame_animation ? primitive.frame_count : 1;
    const int frame       = primitive.has_frame_animation ? primitive.frame : 0;
    const auto rects      = compute_image_draw_rects(
        primitive.image_fit,
        Vector2{.x = bounds.x, .y = bounds.y},
        Vector2{.x = bounds.width, .y = bounds.height},
        Vector2{.x = static_cast<float>(texture->width), .y = static_cast<float>(texture->height)},
        frame,
        frame_count);
    cactus::runtime::raylib::DrawTexturePro(*texture,
                                            rects.source,
                                            rects.dest,
                                            Vector2{.x = 0.0F, .y = 0.0F},
                                            0.0F,
                                            tint_with_opacity(primitive.image_tint, opacity));
} catch (...) {
    std::terminate();
}

// disabled, pressed, hovered, then normal — spec.md "Button presentation
// derives from generic pointer state": generic PointerState (not a
// UI-specific routing state) drives presentation once std.pointer's router
// exists (section 9); until then PointerState is simply absent/false.
[[nodiscard]] CactusColor button_fill_color(const UiPrimitive& primitive) noexcept {
    if (!primitive.effective_enabled) {
        return primitive.button_disabled_color;
    }
    if (primitive.pointer_pressed) {
        return primitive.button_pressed_color;
    }
    if (primitive.pointer_hovered) {
        return primitive.button_hover_color;
    }
    return primitive.button_normal_color;
}

}  // namespace

void render_ui_primitive(const UiPrimitive& primitive) noexcept try {
    auto& queue = ui_queue();
    if (!queue.started) {
        queue.started  = true;
        queue.viewport = active_viewport_storage();
    }
    if (queue.viewport == active_viewport_storage()) {
        queue.primitives.push_back(primitive);
    }
} catch (...) {
    std::terminate();
}

void draw_ui_primitive(const UiPrimitive& primitive) noexcept {
    if (!primitive.effective_visible) {
        return;
    }
    if (primitive.clip_max.x <= primitive.clip_min.x || primitive.clip_max.y <= primitive.clip_min.y) {
        return;
    }

    cactus::runtime::raylib::BeginScissorMode(static_cast<int>(primitive.clip_min.x),
                                              static_cast<int>(primitive.clip_min.y),
                                              static_cast<int>(primitive.clip_max.x - primitive.clip_min.x),
                                              static_cast<int>(primitive.clip_max.y - primitive.clip_min.y));

    const float opacity = std::clamp(primitive.effective_opacity, 0.0F, 1.0F);

    // Visual.scale presents around the entity's own center pivot without
    // altering ComputedLayout's logical/hit rectangle (design decision #6).
    const Vector2 center{.x = primitive.position.x + (primitive.size.x / 2.0F),
                         .y = primitive.position.y + (primitive.size.y / 2.0F)};
    const Vector2 scaled_size{.x = primitive.size.x * primitive.visual_scale.x,
                              .y = primitive.size.y * primitive.visual_scale.y};
    const Rectangle bounds{
        .x      = center.x - (scaled_size.x / 2.0F),
        .y      = center.y - (scaled_size.y / 2.0F),
        .width  = scaled_size.x,
        .height = scaled_size.y,
    };

    if (primitive.has_panel && primitive.panel_background.a > 0) {
        cactus::runtime::raylib::DrawRectangleRec(bounds, tint_with_opacity(primitive.panel_background, opacity));
    }

    if (primitive.has_image) {
        draw_ui_image(primitive, bounds, opacity);
    }

    if (primitive.has_button) {
        cactus::runtime::raylib::DrawRectangleRec(bounds, tint_with_opacity(button_fill_color(primitive), opacity));
    }

    if (primitive.has_text) {
        draw_ui_label(primitive.text_value,
                      primitive.text_font_size,
                      tint_with_opacity(primitive.text_color, opacity),
                      bounds,
                      primitive.text_align);
    } else if (primitive.has_button) {
        draw_ui_label(primitive.button_label,
                      16,
                      tint_with_opacity(primitive.button_text_color, opacity),
                      bounds,
                      kTextAlignCenter);
    }

    if (primitive.has_panel && primitive.panel_border_width > 0.0F && primitive.panel_border_color.a > 0) {
        cactus::runtime::raylib::DrawRectangleLinesEx(
            bounds, primitive.panel_border_width, tint_with_opacity(primitive.panel_border_color, opacity));
    }

    cactus::runtime::raylib::EndScissorMode();
    ++render_debug_state_storage().submitted_ui_primitives;
}

void sort_window_pointer_candidates(std::vector<PointerCandidate>& candidates) noexcept {
    std::ranges::stable_sort(candidates, [](const PointerCandidate& left, const PointerCandidate& right) noexcept {
        if (left.draw_order != right.draw_order) {
            return left.draw_order > right.draw_order;
        }
        return left.creation_ordinal < right.creation_ordinal;
    });
}

void sort_flat_world_pointer_candidates(std::vector<PointerCandidate>& candidates) noexcept {
    std::ranges::stable_sort(candidates, [](const PointerCandidate& left, const PointerCandidate& right) noexcept {
        if (left.priority != right.priority) {
            return left.priority > right.priority;
        }
        return left.creation_ordinal < right.creation_ordinal;
    });
}

void sort_volume_world_pointer_candidates(std::vector<PointerCandidate>& candidates) noexcept {
    std::ranges::stable_sort(candidates, [](const PointerCandidate& left, const PointerCandidate& right) noexcept {
        if (left.distance != right.distance) {
            return left.distance < right.distance;
        }
        return left.creation_ordinal < right.creation_ordinal;
    });
}

entt::entity resolve_pointer_target(const std::vector<PointerCandidate>& ordered_candidates) noexcept {
    for (const auto& candidate : ordered_candidates) {
        if (candidate.enabled) {
            return candidate.entity;
        }
        if (candidate.blocks_lower) {
            return entt::null;
        }
    }
    return entt::null;
}

bool point_in_rect(const Vector2 point, const Vector2 rect_min, const Vector2 rect_max) noexcept {
    return point.x >= rect_min.x && point.x <= rect_max.x && point.y >= rect_min.y && point.y <= rect_max.y;
}

bool point_in_flat_box(const Vector2 point, const Vector2 center, const Vector2 size) noexcept {
    const float half_x = size.x * 0.5F;
    const float half_y = size.y * 0.5F;
    return std::abs(point.x - center.x) <= half_x && std::abs(point.y - center.y) <= half_y;
}

bool point_in_flat_circle(const Vector2 point, const Vector2 center, const float radius) noexcept {
    const float dx = point.x - center.x;
    const float dy = point.y - center.y;
    return ((dx * dx) + (dy * dy)) <= (radius * radius);
}

CactusColor editor_palette_color(const int index) noexcept {
    static constexpr std::array<CactusColor, 6> kPalette{{
        color_from_bytes(230, 41, 55, 255),
        color_from_bytes(0, 228, 48, 255),
        color_from_bytes(0, 121, 241, 255),
        color_from_bytes(253, 249, 0, 255),
        color_from_bytes(200, 122, 255, 255),
        color_from_bytes(255, 161, 0, 255),
    }};
    const int remainder = ((index % 6) + 6) % 6;
    return kPalette[static_cast<std::size_t>(remainder)];
}

std::string editor_mode_label(const int mode) noexcept try {
    switch (mode) {
        case 1:
            return "TRANSLATE";
        case 2:
            return "ROTATE";
        case 3:
            return "SCALE";
        case 4:
            return "PLACE";
        default:
            return "SELECT";
    }
} catch (...) {
    std::terminate();
}

float editor_palette_button_y(const int index) noexcept {
    return 40.0F + (static_cast<float>(index) * 30.0F);
}

Vector2 editor_screen_to_world_2d(Vector2 screen) noexcept {
    const Camera2D cam = get_active_camera_2d();
    return Vector2{
        .x = ((screen.x - cam.offset.x) / cam.zoom) + cam.target.x,
        .y = ((screen.y - cam.offset.y) / cam.zoom) + cam.target.y,
    };
}

Vector2 editor_mouse_delta_2d() noexcept {
    const Camera2D cam  = get_active_camera_2d();
    const Vector2 delta = cactus::runtime::raylib::GetMouseDelta();
    return Vector2{.x = delta.x / cam.zoom, .y = delta.y / cam.zoom};
}

Vector2 screen_delta_to_world_2d(Vector2 delta) noexcept {
    return editor_screen_to_world_2d(delta) - editor_screen_to_world_2d(Vector2{.x = 0.0F, .y = 0.0F});
}

// ── Camera rig lifecycle ──────────────────────────────────────────────────────

namespace {

EditorCameraEnterImpl& camera_enter_impl_storage() noexcept {
    static EditorCameraEnterImpl impl;
    return impl;
}
EditorCameraExitImpl& camera_exit_impl_storage() noexcept {
    static EditorCameraExitImpl impl;
    return impl;
}
EditorApplyCamera2DImpl& apply_camera_2d_impl_storage() noexcept {
    static EditorApplyCamera2DImpl impl;
    return impl;
}
EditorApplyCamera3DImpl& apply_camera_3d_impl_storage() noexcept {
    static EditorApplyCamera3DImpl impl;
    return impl;
}
EditorEntityPosition2DImpl& entity_position_2d_impl_storage() noexcept {
    static EditorEntityPosition2DImpl impl;
    return impl;
}
EditorEntityPosition3DImpl& entity_position_3d_impl_storage() noexcept {
    static EditorEntityPosition3DImpl impl;
    return impl;
}
entt::entity& camera_rig_entity_storage() noexcept {
    static entt::entity ent{entt::null};
    return ent;
}
std::vector<entt::entity>& saved_viewports_storage() noexcept {
    static std::vector<entt::entity> viewports;
    return viewports;
}

}  // namespace

void register_editor_camera_enter_impl(EditorCameraEnterImpl fn) noexcept {
    camera_enter_impl_storage() = std::move(fn);
}
void register_editor_camera_exit_impl(EditorCameraExitImpl fn) noexcept {
    camera_exit_impl_storage() = std::move(fn);
}
void register_editor_apply_camera_2d_impl(EditorApplyCamera2DImpl fn) noexcept {
    apply_camera_2d_impl_storage() = std::move(fn);
}
void register_editor_apply_camera_3d_impl(EditorApplyCamera3DImpl fn) noexcept {
    apply_camera_3d_impl_storage() = std::move(fn);
}
void register_editor_entity_position_2d_impl(EditorEntityPosition2DImpl fn) noexcept {
    entity_position_2d_impl_storage() = std::move(fn);
}
void register_editor_entity_position_3d_impl(EditorEntityPosition3DImpl fn) noexcept {
    entity_position_3d_impl_storage() = std::move(fn);
}

void set_editor_saved_viewports(std::vector<entt::entity> viewports) noexcept {
    saved_viewports_storage() = std::move(viewports);
}
const std::vector<entt::entity>& editor_saved_viewports() noexcept {
    return saved_viewports_storage();
}
entt::entity editor_rig_entity() noexcept {
    return camera_rig_entity_storage();
}
void reset_editor_camera_rig_state() noexcept {
    camera_rig_entity_storage() = entt::entity{entt::null};
    saved_viewports_storage().clear();
}

entt::entity editor_camera_enter(entt::registry& registry, bool use_3d) noexcept {
    if (camera_enter_impl_storage()) {
        camera_rig_entity_storage() = camera_enter_impl_storage()(registry, use_3d);
    }
    return camera_rig_entity_storage();
}
void editor_camera_exit(entt::registry& registry) noexcept {
    if (camera_exit_impl_storage()) {
        camera_exit_impl_storage()(registry, camera_rig_entity_storage());
    }
    camera_rig_entity_storage() = entt::entity{entt::null};
}
void editor_apply_camera_2d(entt::registry& registry, Vector2 view_center, float zoom) noexcept {
    if (apply_camera_2d_impl_storage()) {
        apply_camera_2d_impl_storage()(registry, camera_rig_entity_storage(), view_center, zoom);
    }
}
void editor_apply_camera_3d(entt::registry& registry, Vector3 position, Quat rotation) noexcept {
    if (apply_camera_3d_impl_storage()) {
        apply_camera_3d_impl_storage()(registry, camera_rig_entity_storage(), position, rotation);
    }
}
float editor_wheel_delta() noexcept {
    return cactus::runtime::raylib::GetMouseWheelMove();
}
Vector2 editor_mouse_delta_screen() noexcept {
    return cactus::runtime::raylib::GetMouseDelta();
}
namespace {
bool& quit_request_storage() noexcept {
    static bool requested = false;
    return requested;
}
}  // namespace

namespace {
struct RangeFaultLog {
    std::deque<RangeFault> faults;
    std::size_t count = 0;
};

RangeFaultLog& range_fault_log() noexcept {
    static RangeFaultLog log;
    return log;
}
}  // namespace

std::string describe_range_fault(const RangeFault& fault) {
    const auto write = [&] {
        return std::string{fault.trait} + "." + std::string{fault.field} + " = " + std::to_string(fault.value);
    };
    switch (fault.reason) {
        case RangeFaultReason::OutOfRange:
            return write() + " is outside range(" + std::to_string(fault.lo) + ", " + std::to_string(fault.hi) + ")";
        case RangeFaultReason::StaleContainer:
            return write() + " reads a container that no longer exists";
        case RangeFaultReason::MissingContainerTrait:
            return write() + " reads a container entity that lacks its container trait";
        case RangeFaultReason::SecondCarrier:
            return "single trait " + std::string{fault.trait} + " would get a second carrier";
        case RangeFaultReason::DeadLink:
            return "link " + std::string{fault.trait} + "." + std::string{fault.field} +
                   " names an entity that is gone or lacks its target trait";
        case RangeFaultReason::UnresolvedLink:
            return "lost link " + std::string{fault.trait} + "." + std::string{fault.field} +
                   " stayed unresolved after its `on lost` handler";
        case RangeFaultReason::DimensionTooLarge:
            return "dimension " + std::string{fault.trait} + "." + std::string{fault.field} + " = range(" +
                   std::to_string(fault.lo) + ", " + std::to_string(fault.hi) + ") holds more than " +
                   std::to_string(cactus::runtime::kMaxDimensionValues) + " values";
        case RangeFaultReason::CrossedBounds:
            return std::string{fault.trait} + "." + std::string{fault.field} + " has crossed bounds: clamped(" +
                   fault.bounds_text + ")";
        case RangeFaultReason::OutsideClamp:
            return std::string{fault.trait} + "." + std::string{fault.field} + " = " + fault.value_text +
                   " is outside clamped(" + fault.bounds_text + ")";
        case RangeFaultReason::MissingRateSource:
            return "rate source " + std::string{fault.entity} + "[" + std::string{fault.trait} + "]." +
                   std::string{fault.field} + " is missing, so periodic phase " + std::string{fault.phase} + " stops";
    }
    std::unreachable();
}

std::string clamp_text(int value) {
    return std::to_string(value);
}

std::string clamp_text(float value) {
    return std::format("{}", value);
}

std::string clamp_text(Duration value) {
    return duration_text(value);
}

RangeFault clamp_fault(const ClampCheck& check,
                       RangeFaultReason reason,
                       std::string value_text,
                       std::string_view lo,
                       std::string_view hi) {
    std::string bounds;
    if (check.has_min) {
        bounds = "min = " + std::string{lo};
    }
    if (check.has_max) {
        bounds += (bounds.empty() ? "max = " : ", max = ") + std::string{hi};
    }
    return RangeFault{.trait       = check.trait,
                      .field       = check.field,
                      .reason      = reason,
                      .value_text  = std::move(value_text),
                      .bounds_text = std::move(bounds)};
}

std::vector<RangeFault>*& task_range_faults() noexcept {
    thread_local std::vector<RangeFault>* faults = nullptr;
    return faults;
}

void report_range_fault(const RangeFault& fault) {
    if (auto* task = task_range_faults(); task != nullptr) {
        task->push_back(fault);
        return;
    }
    auto& log = range_fault_log();
    if (log.faults.size() == RUNTIME_FAULT_LOG_CAPACITY) {
        log.faults.pop_front();
    }
    log.faults.push_back(fault);
    ++log.count;
    const auto* outcome = fault.reason == RangeFaultReason::MissingRateSource ? "" : "; the command did nothing";
    std::clog << "cactus: warning: " << describe_range_fault(fault) << outcome << '\n';
}

void report_missing_rate_source(const PhaseRateSource& source) {
    report_range_fault(RangeFault{.trait  = source.trait,
                                  .field  = source.field,
                                  .reason = RangeFaultReason::MissingRateSource,
                                  .entity = source.entity,
                                  .phase  = source.phase});
}

// ── Parallel handlers ─────────────────────────────────────────────────────────

namespace {

// Spins briefly before sleeping: batches of one frame follow each other within
// microseconds, and a condition-variable wake-up costs more than a short handler.
template <typename Ready>
bool spin_until(const Ready& ready) {
    constexpr auto kSpin = std::chrono::microseconds{200};
    const auto deadline  = std::chrono::steady_clock::now() + kSpin;
    for (std::uint32_t round = 1;; ++round) {
        if (ready()) {
            return true;
        }
        if (round % 64U == 0 && std::chrono::steady_clock::now() > deadline) {
            return false;
        }
#if defined(_M_X64) || defined(__x86_64__)
        _mm_pause();
#else
        std::this_thread::yield();
#endif
    }
}

// Workers claim a batch's tasks by index; the caller helps after its own work
// and returns once every task is done and no worker still holds the batch.
class WorkerPool {
public:
    explicit WorkerPool(std::size_t workers) {
        threads_.reserve(workers);
        for (std::size_t index = 0; index < workers; ++index) {
            threads_.emplace_back([this](const std::stop_token& stop) { work(stop); });
        }
    }
    WorkerPool(const WorkerPool&)            = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;
    WorkerPool(WorkerPool&&)                 = delete;
    WorkerPool& operator=(WorkerPool&&)      = delete;
    ~WorkerPool() {
        for (auto& thread : threads_) {
            thread.request_stop();
        }
        {
            const std::scoped_lock lock(mutex_);
            published_.store(++generation_, std::memory_order_release);
        }
        wake_.notify_all();
    }

    void run(std::span<const std::function<void()>> tasks, const std::function<void()>& main_work) {
        if (threads_.empty() || tasks.empty()) {
            main_work();
            for (const auto& task : tasks) {
                task();
            }
            return;
        }
        Batch batch{.tasks = tasks, .next = 0, .remaining = tasks.size()};
        bool sleeping = false;
        {
            const std::scoped_lock lock(mutex_);
            batch_   = &batch;
            failure_ = nullptr;
            published_.store(++generation_, std::memory_order_release);
            sleeping = sleepers_ > 0;
        }
        if (sleeping) {
            wake_.notify_all();
        }
        std::exception_ptr main_failure;
        try {
            main_work();
        } catch (...) {
            main_failure = std::current_exception();
        }
        claim(batch);
        const auto done = [&] {
            return batch.remaining.load(std::memory_order_acquire) == 0 &&
                   active_.load(std::memory_order_acquire) == 0;
        };
        (void)spin_until(done);
        std::exception_ptr task_failure;
        {
            std::unique_lock lock(mutex_);
            main_waiting_ = true;
            done_.wait(lock, done);
            main_waiting_ = false;
            batch_        = nullptr;
            task_failure  = failure_;
        }
        if (main_failure) {
            std::rethrow_exception(main_failure);
        }
        if (task_failure) {
            std::rethrow_exception(task_failure);
        }
    }

private:
    struct Batch {
        std::span<const std::function<void()>> tasks;
        std::atomic<std::size_t> next;
        std::atomic<std::size_t> remaining;
    };

    void claim(Batch& batch) {
        for (auto index = batch.next.fetch_add(1, std::memory_order_relaxed); index < batch.tasks.size();
             index      = batch.next.fetch_add(1, std::memory_order_relaxed)) {
            try {
                batch.tasks[index]();
            } catch (...) {
                const std::scoped_lock lock(mutex_);
                if (!failure_) {
                    failure_ = std::current_exception();
                }
            }
            batch.remaining.fetch_sub(1, std::memory_order_acq_rel);
        }
    }

    void work(const std::stop_token& stop) {
        std::uint64_t seen = 0;
        while (true) {
            (void)spin_until([&] { return published_.load(std::memory_order_acquire) != seen; });
            Batch* batch = nullptr;
            {
                std::unique_lock lock(mutex_);
                if (generation_ == seen) {
                    ++sleepers_;
                    wake_.wait(lock, [&] { return generation_ != seen; });
                    --sleepers_;
                }
                seen = generation_;
                if (stop.stop_requested()) {
                    return;
                }
                if (batch_ == nullptr) {
                    continue;
                }
                batch = batch_;
                active_.fetch_add(1, std::memory_order_acq_rel);
            }
            claim(*batch);
            {
                const std::scoped_lock lock(mutex_);
                active_.fetch_sub(1, std::memory_order_acq_rel);
                if (main_waiting_) {
                    done_.notify_one();
                }
            }
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable done_;
    Batch* batch_ = nullptr;  // guarded by mutex_
    // Workers holding batch_; changed only under mutex_, read without it while spinning.
    std::atomic<std::size_t> active_{0};
    std::exception_ptr failure_;    // guarded by mutex_
    std::uint64_t generation_ = 0;  // guarded by mutex_
    std::atomic<std::uint64_t> published_{0};  // generation_, for workers spinning without the lock
    std::size_t sleepers_ = 0;                 // guarded by mutex_
    bool main_waiting_    = false;             // guarded by mutex_
    std::vector<std::jthread> threads_;
};

struct ParallelWorkers {
    std::optional<std::size_t> requested;
    std::unique_ptr<WorkerPool> pool;
};

ParallelWorkers& parallel_workers() {
    static ParallelWorkers workers;
    return workers;
}

// Hyperthreads sharing a core slowed levels down, so count cores as half the hardware threads.
std::size_t default_worker_count() {
    const auto cores = std::thread::hardware_concurrency() / 2;
    return cores > 1 ? cores - 1 : 0;
}

WorkerPool& worker_pool() {
    auto& workers = parallel_workers();
    if (!workers.pool) {
        workers.pool = std::make_unique<WorkerPool>(workers.requested.value_or(default_worker_count()));
    }
    return *workers.pool;
}

}  // namespace

void set_parallel_workers(std::optional<std::size_t> count) {
    auto& workers = parallel_workers();
    workers.pool.reset();
    workers.requested = count;
}

void start_parallel_workers() {
    (void)worker_pool();
}

void run_parallel_batch(std::span<const std::function<void()>> worker_tasks, const std::function<void()>& main_work) {
    if (!worker_tasks.empty()) {
        count_parallel_batch(worker_tasks.size());
    }
    worker_pool().run(worker_tasks, main_work);
}

std::vector<entt::entity> owners_of(const HierarchyIndex* hierarchy, entt::entity entity) {
    std::vector<entt::entity> owners;
    if (hierarchy == nullptr || entity == entt::null) {
        return owners;
    }
    // The bound only matters for a host-made cycle.
    for (auto owner = hierarchy->parent_of(entity); owner != entt::null && owners.size() <= hierarchy->node_count();
         owner      = hierarchy->parent_of(owner)) {
        owners.push_back(owner);
    }
    return owners;
}

namespace {

bool carrier_departs(SingleRound& round) {
    if (round.departs.has_value()) {
        return *round.departs;
    }
    const auto departs = [&](const StructuralCommand& command) {
        switch (command.kind) {
            case StructuralCommand::Kind::Destroy:
                return command.subject == round.carrier || std::ranges::contains(round.owners, command.subject);
            case StructuralCommand::Kind::Remove:
                return command.subject == round.carrier && command.removed == round.trait;
            case StructuralCommand::Kind::Spawn:
            case StructuralCommand::Kind::Add:
            case StructuralCommand::Kind::Set:
                return false;
        }
        std::unreachable();
    };
    round.departs = round.carrier != entt::null && round.commands != nullptr &&
                    std::ranges::any_of(*round.commands, departs);
    return *round.departs;
}

// Re-adding to a carrier that stays changes nothing about who carries the trait.
bool readds_staying_carrier(SingleRound& round, entt::entity receiver, bool fresh) {
    return !fresh && receiver == round.carrier && !carrier_departs(round);
}

}  // namespace

bool admits_single(SingleRound& round, entt::entity receiver, bool fresh, std::string_view trait) {
    if (readds_staying_carrier(round, receiver, fresh)) {
        return true;
    }
    const bool given = round.given != entt::null && (fresh || round.given_fresh || round.given != receiver);
    const bool held  = round.carrier != entt::null && receiver != round.carrier && !carrier_departs(round);
    if (!given && !held) {
        return true;
    }
    report_range_fault(RangeFault{.trait = trait, .reason = RangeFaultReason::SecondCarrier});
    return false;
}

void give_single(SingleRound& round, entt::entity receiver, bool fresh) {
    if (readds_staying_carrier(round, receiver, fresh)) {
        return;
    }
    round.given       = receiver;
    round.given_fresh = fresh;
}

bool passes_range_check(const std::optional<RangeFault>& fault) {
    if (fault.has_value()) {
        report_range_fault(*fault);
        return false;
    }
    return true;
}

const std::deque<RangeFault>& runtime_faults() noexcept {
    return range_fault_log().faults;
}

std::size_t runtime_fault_count() noexcept {
    return range_fault_log().count;
}

void clear_runtime_faults() noexcept {
    auto& log = range_fault_log();
    log.faults.clear();
    log.count = 0;
}

void request_quit() noexcept {
    quit_request_storage() = true;
}
bool quit_requested() noexcept {
    return quit_request_storage();
}
void reset_quit_request() noexcept {
    quit_request_storage() = false;
}

void set_cursor_captured(const bool captured) noexcept {
    if (captured) {
        cactus::runtime::raylib::DisableCursor();
        return;
    }
    cactus::runtime::raylib::EnableCursor();
}
Vector2 editor_entity_position_2d(entt::registry& registry, entt::entity entity_id) noexcept {
    if (entity_position_2d_impl_storage()) {
        return entity_position_2d_impl_storage()(registry, entity_id);
    }
    return Vector2{.x = 0.0F, .y = 0.0F};
}
Vector3 editor_entity_position_3d(entt::registry& registry, entt::entity entity_id) noexcept {
    if (entity_position_3d_impl_storage()) {
        return entity_position_3d_impl_storage()(registry, entity_id);
    }
    return Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F};
}

}  // namespace cactus::runtime::entt_backend

namespace cactus::runtime::entt_backend {

std::uint64_t PairSlotTable::key_of(entt::entity from, entt::entity to) noexcept {
    return (static_cast<std::uint64_t>(entt::to_integral(from)) << 32U) |
           static_cast<std::uint64_t>(entt::to_integral(to));
}

std::size_t PairSlotTable::home_of(std::uint64_t key) const noexcept {
    // splitmix64 finalizer: entity ids are dense, so the raw key would cluster.
    key ^= key >> 30U;
    key *= 0xBF58476D1CE4E5B9ULL;
    key ^= key >> 27U;
    key *= 0x94D049BB133111EBULL;
    key ^= key >> 31U;
    return static_cast<std::size_t>(key) & (buckets_.size() - 1);
}

std::uint32_t PairSlotTable::find(entt::entity from, entt::entity to) const noexcept {
    if (buckets_.empty()) {
        return kNone;
    }
    const auto key = key_of(from, to);
    for (auto index = home_of(key);; index = (index + 1) & (buckets_.size() - 1)) {
        const auto& bucket = buckets_[index];
        if (bucket.slot == kNone) {
            return kNone;
        }
        if (bucket.key == key) {
            return bucket.slot;
        }
    }
}

void PairSlotTable::insert(entt::entity from, entt::entity to, std::uint32_t slot) {
    if ((size_ + 1) * 2 > buckets_.size()) {
        grow();
    }
    const auto key = key_of(from, to);
    auto index     = home_of(key);
    while (buckets_[index].slot != kNone) {
        index = (index + 1) & (buckets_.size() - 1);
    }
    buckets_[index] = Bucket{.key = key, .slot = slot};
    ++size_;
}

void PairSlotTable::erase(entt::entity from, entt::entity to) noexcept {
    if (buckets_.empty()) {
        return;
    }
    const auto mask = buckets_.size() - 1;
    const auto key  = key_of(from, to);
    auto hole       = home_of(key);
    while (buckets_[hole].slot != kNone && buckets_[hole].key != key) {
        hole = (hole + 1) & mask;
    }
    if (buckets_[hole].slot == kNone) {
        return;
    }
    // Backward shift: pull later entries of the probe run into the hole.
    for (auto next = (hole + 1) & mask; buckets_[next].slot != kNone; next = (next + 1) & mask) {
        const auto home = home_of(buckets_[next].key);
        if (((next - home) & mask) >= ((next - hole) & mask)) {
            buckets_[hole] = buckets_[next];
            hole           = next;
        }
    }
    buckets_[hole] = Bucket{};
    --size_;
}

void PairSlotTable::clear() noexcept {
    std::ranges::fill(buckets_, Bucket{});
    size_ = 0;
}

void PairSlotTable::grow() {
    auto old = std::move(buckets_);
    buckets_.assign(old.empty() ? 16 : old.size() * 2, Bucket{});
    size_ = 0;
    for (const auto& bucket : old) {
        if (bucket.slot == kNone) {
            continue;
        }
        auto index = home_of(bucket.key);
        while (buckets_[index].slot != kNone) {
            index = (index + 1) & (buckets_.size() - 1);
        }
        buckets_[index] = bucket;
        ++size_;
    }
}

}  // namespace cactus::runtime::entt_backend
