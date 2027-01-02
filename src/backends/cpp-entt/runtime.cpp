#include "backends/cpp-entt/runtime.hpp"
#include "backends/cpp-entt/runtime_internal.hpp"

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

static void release_viewport_surfaces() noexcept;

namespace {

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

struct TextSubmission2D {
    Vector2 position{};
    float rotation_deg{0.0F};
    Vector2 scale{.x = 1.0F, .y = 1.0F};
    int font_size{32};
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

std::vector<TextSubmission2D>& text_2d_queue() noexcept {
    static std::vector<TextSubmission2D> queue;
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

std::unordered_map<int, TextureResourceEntry>& textures() noexcept try {
    static std::unordered_map<int, TextureResourceEntry> entries;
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

}  // namespace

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

// A missing or undecodable texture shows this magenta-and-black checkerboard,
// with these dimensions for both drawing and UI measurement.
constexpr int kTextureFallbackSize   = 32;
constexpr int kTextureFallbackSquare = 8;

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

entt::entity& active_viewport_storage() noexcept {
    static entt::entity viewport{entt::null};
    return viewport;
}

// Outside a viewport loop the screen shows both worlds through the active cameras.
bool& active_viewport_flat_storage() noexcept {
    static bool flat = true;
    return flat;
}

bool& active_viewport_volume_storage() noexcept {
    static bool volume = true;
    return volume;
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

}  // namespace

RenderDebugState& render_debug_state_storage() noexcept {
    static RenderDebugState state;
    return state;
}

std::pmr::unsynchronized_pool_resource& render_queue_resource() noexcept {
    static std::pmr::unsynchronized_pool_resource resource;
    return resource;
}

void note_missing_asset() noexcept {
    ++render_debug_state_storage().missing_assets;
}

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

std::uint64_t& render_frame_counter() noexcept {
    static std::uint64_t frame = 1;
    return frame;
}

RuntimeBinding bind_runtime(GeneratedProjectInfo project) noexcept {
    return RuntimeBinding{project};
}

const RenderDebugState& render_debug_state() noexcept {
    return render_debug_state_storage();
}

void begin_flat_render_frame() noexcept {
    ++render_frame_counter();
    active_viewport_storage()        = entt::null;
    active_viewport_flat_storage()   = true;
    active_viewport_volume_storage() = true;
    auto& debug             = render_debug_state_storage();
    debug.voxel_faces_drawn = 0;
    debug.voxel_draw_calls  = 0;
    debug.voxel_draw_frames.clear();
    debug.drawing_rule_draws.clear();
    text_2d_queue().clear();
    screen_label_queue().clear();
    debug.used_default_3d_camera    = false;
    debug.active_point_lights       = 0;
    debug.active_directional_lights = 0;
    debug.used_lit_mesh_shader      = false;
    debug.submitted_mesh_colors.clear();
    debug.submitted_model_colors.clear();
    debug.uploaded_light_colors.clear();
    debug.uploaded_light_positions.clear();
    debug.submitted_text_3d_positions.clear();
    debug.submitted_text_3d_colors.clear();
    debug.animated_model_submissions.clear();
}

bool active_viewport_volume() noexcept {
    return active_viewport_volume_storage();
}

void flush_flat_viewport() noexcept {
    flush_text_2d_queue();
    text_2d_queue().clear();
}

void release_flat_render_resources() noexcept {
    render_debug_state_storage() = {};
    text_2d_queue().clear();
    screen_label_queue().clear();
    release_viewport_surfaces();
    ui_queue() = UiQueue{};
    clear_texture_store();
    cached_asset_root().reset();
    shared_asset_registry().clear_diagnostics();
}

void draw_ui_primitive(const UiPrimitive& primitive) noexcept;
static void run_deferred_drawing_rules() noexcept;

void end_flat_render_frame() noexcept {
    flush_flat_viewport();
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

void set_active_viewport_entity(entt::entity viewport) noexcept {
    active_viewport_storage() = viewport;
}

entt::entity active_viewport_entity() noexcept {
    return active_viewport_storage();
}

void set_active_viewport_cameras(bool flat, bool volume) noexcept {
    active_viewport_flat_storage()   = flat;
    active_viewport_volume_storage() = volume;
}

bool active_viewport_flat() noexcept {
    return active_viewport_flat_storage();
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

void TreeWalkOrder::arrange(const entt::registry& registry,
                            const HierarchyIndex& index,
                            std::span<const std::span<const entt::entity>> targets,
                            HierarchyStrategy strategy,
                            bool parents_first) {
    rules_.resize(targets.size());
    strategy = targets.size() > 1 ? HierarchyStrategy::DepthOrder : hierarchy_strategy_override().value_or(strategy);
    if (strategy == HierarchyStrategy::CreationSweep) {
        steps_     = 1;
        auto& rule = rules_.front();
        rule.ordered.assign(targets.front().begin(), targets.front().end());
        if (!parents_first) {
            std::ranges::reverse(rule.ordered);
        }
        rule.starts.assign({0, rule.ordered.size()});
        return;
    }
    ++run_;
    steps_ = 0;
    for (const auto entity : targets | std::views::join) {
        steps_ = std::max(steps_, depth_of(registry, index, entity) + 1);
    }
    for (std::size_t rule = 0; rule < targets.size(); ++rule) {
        sort_by_rank(rules_[rule], targets[rule], parents_first);
    }
}

std::span<const entt::entity> TreeWalkOrder::step(std::size_t rule, std::size_t step) const {
    const auto& [ordered, starts] = rules_.at(rule);
    return std::span(ordered).subspan(starts.at(step), starts.at(step + 1) - starts.at(step));
}

std::span<const entt::entity> TreeWalkOrder::all(std::size_t rule) const {
    return rules_.at(rule).ordered;
}

// Only live entities get a depth: a destroyed parent may share its slot with a new entity.
std::size_t TreeWalkOrder::depth_of(const entt::registry& registry, const HierarchyIndex& index, entt::entity entity) {
    const auto slot = [&](entt::entity node) -> Depth& {
        const auto position = static_cast<std::size_t>(entt::to_entity(node));
        if (position >= depths_.size()) {
            depths_.resize(position + 1);
        }
        return depths_[position];
    };
    climb_.clear();
    auto node = entity;
    while (registry.valid(node) && slot(node).run != run_) {
        climb_.push_back(node);
        node = index.parent_of(node);
    }
    auto depth = registry.valid(node) ? slot(node).depth + 1 : std::size_t{0};
    for (const auto below : climb_ | std::views::reverse) {
        slot(below) = {.run = run_, .depth = depth++};
    }
    return slot(entity).depth;
}

// A counting sort, stable, so targets of one depth keep their creation order.
void TreeWalkOrder::sort_by_rank(Rule& rule, std::span<const entt::entity> targets, bool parents_first) const {
    const auto rank = [&](entt::entity entity) {
        const auto depth = depths_[static_cast<std::size_t>(entt::to_entity(entity))].depth;
        return parents_first ? depth : steps_ - 1 - depth;
    };
    rule.ordered.resize(targets.size());
    rule.starts.assign(steps_ + 2, 0);
    for (const auto entity : targets) {
        ++rule.starts[rank(entity) + 2];
    }
    std::partial_sum(rule.starts.begin(), rule.starts.end(), rule.starts.begin());
    for (const auto entity : targets) {
        rule.ordered[rule.starts[rank(entity) + 1]++] = entity;
    }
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

bool StaticGrid3D::holds(entt::entity entity, std::size_t owner, Vector3 min, Vector3 max) const noexcept {
    const auto slot = find(entity);
    return slot != SparseSlots::kNone && (members_[slot].owners & owner_mask(owner)) != 0 &&
           same_bounds(members_[slot].min, members_[slot].max, min, max);
}

void StaticGrid3D::release(std::size_t owner) {
    const auto bit = owner_mask(owner);
    for (std::uint32_t slot = 0; slot < members_.size(); ++slot) {
        auto& member = members_[slot];
        if (member.entity == entt::null || (member.owners & bit) == 0) {
            continue;
        }
        member.owners &= ~bit;
        if (member.owners == 0) {
            drop(slot);
        }
    }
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

// ── Frame-local consumed input ────────────────────────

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
    count_drawing_shader_load();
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
    count_drawing_pass();
    flush_flat_viewport();
    const Rectangle rect = active_viewport_rect();
    const Camera2D screen{.offset = {.x = rect.x, .y = rect.y}, .target = {}, .rotation = 0.0F, .zoom = 1.0F};
    cactus::runtime::raylib::BeginMode2D(world_space ? get_active_camera_2d() : screen);
    batch.rows       = 0;
    batch.draw_calls = 0;
    batch.digest     = cactus::runtime::kFnv1aBasis;
    batch.records.clear();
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
    entry.digest = cactus::runtime::fnv1a_bytes(entry.digest, &batch.digest, sizeof(batch.digest));
    entry.records.insert(entry.records.end(), batch.records.begin(), batch.records.end());
    entry.stride = batch.stride;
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
#ifdef CACTUS_RAYLIB_FAKE
    if (drawing_rule_digests() && records != nullptr) {
        batch.digest = cactus::runtime::fnv1a_bytes(batch.digest, records, count * static_cast<std::size_t>(stride));
        const auto* bytes = static_cast<const unsigned char*>(records);
        batch.records.assign(bytes, bytes + (count * static_cast<std::size_t>(stride)));
    }
#else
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
#ifdef CACTUS_RAYLIB_FAKE
    if (drawing_rule_digests()) {
        const std::array<std::size_t, 2> run{first, count};
        batch.digest = cactus::runtime::fnv1a_bytes(batch.digest, run.data(), sizeof(run));
    }
#else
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
    flush_flat_viewport();
    auto& target = viewport_target_storage();
    if (target.surface == nullptr) {
        cactus::runtime::raylib::EndScissorMode();
        return;
    }
    cactus::runtime::raylib::EndTextureMode();
    target.surface->front = 1 - target.surface->front;
    target                = {};
}

void resume_viewport_target() noexcept {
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

Vector2 screen_size() noexcept {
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

Vector2 screen_to_world_2d(Vector2 screen) noexcept {
    const Camera2D cam = get_active_camera_2d();
    return Vector2{
        .x = ((screen.x - cam.offset.x) / cam.zoom) + cam.target.x,
        .y = ((screen.y - cam.offset.y) / cam.zoom) + cam.target.y,
    };
}

Vector2 screen_delta_to_world_2d(Vector2 delta) noexcept {
    return screen_to_world_2d(delta) - screen_to_world_2d(Vector2{.x = 0.0F, .y = 0.0F});
}

// ── Positions by handle ──────────────────────────────────────────────────────

namespace {

EntityPosition2DImpl& entity_position_2d_impl_storage() noexcept {
    static EntityPosition2DImpl impl;
    return impl;
}
EntityPosition3DImpl& entity_position_3d_impl_storage() noexcept {
    static EntityPosition3DImpl impl;
    return impl;
}
}  // namespace

void register_entity_position_2d_impl(EntityPosition2DImpl fn) noexcept {
    entity_position_2d_impl_storage() = std::move(fn);
}
void register_entity_position_3d_impl(EntityPosition3DImpl fn) noexcept {
    entity_position_3d_impl_storage() = std::move(fn);
}

float wheel_delta() noexcept {
    return cactus::runtime::raylib::GetMouseWheelMove();
}
Vector2 mouse_delta() noexcept {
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

namespace {

// The hierarchy as the commands of a round change it, on top of the state before the round.
class RoundHierarchy {
public:
    RoundHierarchy(const entt::registry& registry, const HierarchyIndex& hierarchy)
        : registry_(&registry)
        , hierarchy_(&hierarchy) {}

    // Whether `ancestor` is `entity` or one of its owners.
    [[nodiscard]] bool owns(entt::entity ancestor, entt::entity entity) const {
        return any_owner(entity, [&](entt::entity owner) { return owner == ancestor; });
    }

    [[nodiscard]] bool alive(entt::entity entity) const {
        return entity != entt::null && (registry_->valid(entity) || spawned_.contains(entity)) &&
               !any_owner(entity, [&](entt::entity owner) { return destroyed_.contains(owner); });
    }

    void spawn(entt::entity entity, entt::entity parent) {
        spawned_.insert(entity);
        attach(entity, parent);
    }

    void attach(entt::entity entity, entt::entity parent) {
        if (alive(entity) && !owns(entity, parent)) {
            parents_[entity] = alive(parent) ? parent : entt::entity{entt::null};
        }
    }

    void destroy(entt::entity entity) {
        destroyed_.insert(entity);
    }

private:
    template <typename Test>
    [[nodiscard]] bool any_owner(entt::entity entity, Test test) const {
        // The bound only matters for a host-made cycle.
        const auto bound = hierarchy_->node_count() + parents_.size();
        for (std::size_t steps = 0; entity != entt::null && steps <= bound; ++steps) {
            if (test(entity)) {
                return true;
            }
            const auto changed = parents_.find(entity);
            entity             = changed != parents_.end() ? changed->second : hierarchy_->parent_of(entity);
        }
        return false;
    }

    const entt::registry* registry_;
    const HierarchyIndex* hierarchy_;
    std::unordered_map<entt::entity, entt::entity> parents_;
    std::unordered_set<entt::entity> spawned_;
    std::unordered_set<entt::entity> destroyed_;
};

bool removes_from_carrier(const SingleRound& round, const CommandEffect& effect) {
    return effect.subject == round.carrier && effect.removed == round.trait;
}

// Follows the commands in order: a destroy takes the carrier only if it owns the carrier at that point.
bool departs_in_order(const SingleRound& round, RoundHierarchy hierarchy) {
    for (const auto& command : *round.commands) {
        const auto effect = command.effect();
        switch (command.kind) {
            case StructuralCommand::Kind::Destroy:
                if (!hierarchy.alive(effect.subject)) {
                    break;
                }
                if (hierarchy.owns(effect.subject, round.carrier)) {
                    return true;
                }
                hierarchy.destroy(effect.subject);
                break;
            case StructuralCommand::Kind::Remove:
                if (removes_from_carrier(round, effect)) {
                    return true;
                }
                [[fallthrough]];
            case StructuralCommand::Kind::Add:
                if (effect.changes_parent) {
                    hierarchy.attach(effect.subject, effect.parent);
                }
                break;
            case StructuralCommand::Kind::Spawn:
                hierarchy.spawn(effect.subject, effect.parent);
                break;
            case StructuralCommand::Kind::Set:
                break;
        }
    }
    return false;
}

bool carrier_departs(SingleRound& round) {
    if (round.departs.has_value()) {
        return *round.departs;
    }
    const auto departs = [&](const StructuralCommand& command) {
        switch (command.kind) {
            case StructuralCommand::Kind::Destroy:
                return command.subject == round.carrier || std::ranges::contains(round.owners, command.subject);
            case StructuralCommand::Kind::Remove:
                return removes_from_carrier(round, command.effect());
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
bool readds_staying_carrier(SingleRound& round, entt::entity receiver, bool on_child) {
    return !on_child && receiver == round.carrier && !carrier_departs(round);
}

}  // namespace

void start_single_round(SingleRound& round,
                        const entt::registry& registry,
                        const HierarchyIndex* hierarchy,
                        bool changes_parent) {
    if (hierarchy == nullptr || round.carrier == entt::null) {
        return;
    }
    if (changes_parent) {
        round.departs = departs_in_order(round, RoundHierarchy{registry, *hierarchy});
        return;
    }
    // The bound only matters for a host-made cycle.
    for (auto owner = hierarchy->parent_of(round.carrier);
         registry.valid(owner) && round.owners.size() <= hierarchy->node_count();
         owner = hierarchy->parent_of(owner)) {
        round.owners.push_back(owner);
    }
}

bool admits_single(SingleRound& round, entt::entity receiver, bool on_child, std::string_view trait) {
    if (readds_staying_carrier(round, receiver, on_child)) {
        return true;
    }
    const bool given = round.given != entt::null && (on_child || round.given_on_child || round.given != receiver);
    const bool held  = round.carrier != entt::null && receiver != round.carrier && !carrier_departs(round);
    if (!given && !held) {
        return true;
    }
    report_range_fault(RangeFault{.trait = trait, .reason = RangeFaultReason::SecondCarrier});
    return false;
}

void give_single(SingleRound& round, entt::entity receiver, bool on_child) {
    if (readds_staying_carrier(round, receiver, on_child)) {
        return;
    }
    round.given       = receiver;
    round.given_on_child = on_child;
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
Vector2 entity_position_2d(entt::registry& registry, entt::entity entity_id) noexcept {
    if (entity_position_2d_impl_storage()) {
        return entity_position_2d_impl_storage()(registry, entity_id);
    }
    return Vector2{.x = 0.0F, .y = 0.0F};
}
Vector3 entity_position_3d(entt::registry& registry, entt::entity entity_id) noexcept {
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
