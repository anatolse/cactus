#include "backends/cpp-entt/runtime_internal.hpp"

#include "backends/cpp-entt/raylib_io.hpp"

#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <memory_resource>
#include <ranges>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace cactus::runtime::entt_backend {

namespace {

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

std::pmr::vector<ModelSubmission>& model_queue() noexcept {
    static std::pmr::vector<ModelSubmission> queue{&render_queue_resource()};
    return queue;
}

std::unordered_map<int, ModelResourceEntry>& models() noexcept try {
    static std::unordered_map<int, ModelResourceEntry> entries;
    return entries;
} catch (...) {
    std::terminate();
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

// Maximum bones the skinned shader supports; must match MAX_BONES in the
// skinned vertex shader (128 mat4 = 512 vec4 uniform components, within the
// GL 3.3 guaranteed 1024). Models exceeding this render unskinned (D2).
constexpr int kMaxSkinningBones = 128;

// raylib 6.0 bakes glTF clips at GLTF_FRAMERATE = 60 keyframes per second
// (rmodels.c), so animation frame = time in seconds * this rate. Pinned here;
// re-verify against GLTF_FRAMERATE on any raylib upgrade.
constexpr float kGltfKeyframesPerSecond = 60.0F;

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

void begin_model_frame() noexcept {
    model_queue().clear();
}

void flush_models() noexcept {
    if (active_viewport_volume()) {
        flush_model_queue();
    }
    model_queue().clear();
}

void release_models() noexcept {
    model_queue().clear();
    clear_model_store();
}

}  // namespace cactus::runtime::entt_backend
