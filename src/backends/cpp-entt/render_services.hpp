#pragma once

#include "frontend/semantic_analyzer.hpp"

#include <string>

namespace cactus {

// The optional 3D rendering services a standalone program can use. The flat path is always linked.
struct RenderServices {
    bool lighting = false;
    bool meshes   = false;
    bool models   = false;
    bool voxels   = false;
    bool text_3d  = false;

    [[nodiscard]] bool any() const noexcept { return lighting || meshes || models || voxels || text_3d; }
    bool operator==(const RenderServices&) const = default;
};

// The services some reachable operation of `program` can use, closed over their dependencies.
[[nodiscard]] RenderServices select_render_services(const DecoratedProgram& program);

// The generated frame functions that call the flat frame and only the selected services.
[[nodiscard]] std::string emit_render_frame_functions(const RenderServices& services);

}  // namespace cactus
