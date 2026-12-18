#include "backends/cpp-entt/runtime_internal.hpp"

#include "backends/cpp-entt/raylib_io.hpp"

#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <memory_resource>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace cactus::runtime::entt_backend {

namespace {

struct PointLightSubmission {
    Vector3 position{};
    CactusColor color{};
    float range{10.0F};
};

struct DirectionalLightSubmission {
    Vector3 direction{};
    CactusColor color{};
};

std::pmr::vector<PointLightSubmission>& point_light_queue() noexcept {
    static std::pmr::vector<PointLightSubmission> queue{&render_queue_resource()};
    return queue;
}

std::pmr::vector<DirectionalLightSubmission>& directional_light_queue() noexcept {
    static std::pmr::vector<DirectionalLightSubmission> queue{&render_queue_resource()};
    return queue;
}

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

void clear_lighting_shader() noexcept {
    for (auto* state : {&lighting_shader_state(), &skinned_lighting_shader_state()}) {
        if (state->loaded && cactus::runtime::raylib::IsWindowReady()) {
            UnloadShader(state->shader);
        }
        reset_lighting_shader_state(*state);
    }
}

// Point lights fill the shared kMaxMeshLights budget first, then directional
// lights fill whatever remains.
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

}  // namespace

LightingShaderState& lighting_shader_state() noexcept {
    static LightingShaderState state{};
    return state;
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

void begin_lighting_frame() noexcept {
    point_light_queue().clear();
    directional_light_queue().clear();
}

void flush_lighting() noexcept {
    point_light_queue().clear();
    directional_light_queue().clear();
}

void release_lighting() noexcept {
    flush_lighting();
    clear_lighting_shader();
}

}  // namespace cactus::runtime::entt_backend
