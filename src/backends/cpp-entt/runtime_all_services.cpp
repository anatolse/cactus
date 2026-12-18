#include "backends/cpp-entt/runtime_internal.hpp"

// The full-service frame for hosts and tests that drive the runtime directly.
// A generated standalone program calls only its own services and never these.

namespace cactus::runtime::entt_backend {

namespace {

void flush_render_services() noexcept {
    flush_voxels();
    flush_meshes();
    flush_models();
    flush_text_3d();
    flush_lighting();
}

}  // namespace

void begin_render_frame() noexcept {
    begin_flat_render_frame();
    begin_voxel_frame();
    begin_mesh_frame();
    begin_model_frame();
    begin_text_3d_frame();
    begin_lighting_frame();
}

void flush_viewport_3d() noexcept {
    flush_render_services();
    flush_flat_viewport();
}

void end_render_frame() noexcept {
    flush_render_services();
    end_flat_render_frame();
}

void reset_render_debug_state() noexcept {
    release_voxels();
    release_meshes();
    release_models();
    release_text_3d();
    release_lighting();
    release_flat_render_resources();
}

void release_render_resources() noexcept {
    reset_render_debug_state();
}

}  // namespace cactus::runtime::entt_backend
