#include "backends/cpp-entt/render_services.hpp"

#include <algorithm>
#include <array>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>

namespace cactus {

namespace {

struct ServiceUse {
    std::string_view rule;
    RenderServices services;
};

// The stdlib renderers that submit to an optional service.
constexpr std::array kStdlibServiceUses{
    ServiceUse{.rule = "std.render.meshes.MeshRenderer", .services = {.meshes = true}},
    ServiceUse{.rule = "std.render.meshes.PointLightRender", .services = {.lighting = true}},
    ServiceUse{.rule = "std.render.meshes.DirectionalLightRender", .services = {.lighting = true}},
    ServiceUse{.rule = "std.render.models.ModelRender", .services = {.models = true}},
    ServiceUse{.rule = "std.render.models.ModelAnimation", .services = {.models = true}},
    ServiceUse{.rule = "std.voxel.volume.RenderVolumes", .services = {.voxels = true}},
    ServiceUse{.rule = "std.voxel.volume.PlayFlipbooks", .services = {.voxels = true}},
    ServiceUse{.rule = "std.render.text.TextRenderer3D", .services = {.text_3d = true}},
};

constexpr RenderServices kEveryService{.lighting = true, .meshes = true, .models = true, .voxels = true, .text_3d = true};

void add(RenderServices& to, const RenderServices& from) noexcept {
    to.lighting = to.lighting || from.lighting;
    to.meshes   = to.meshes || from.meshes;
    to.models   = to.models || from.models;
    to.voxels   = to.voxels || from.voxels;
    to.text_3d  = to.text_3d || from.text_3d;
}

bool is_stdlib_extern_rule(const DecoratedProgram& program, const SymbolId& rule) {
    return program.ast != nullptr && std::ranges::any_of(program.ast->declarations, [&](const auto& declaration) {
               const auto* node = std::get_if<ExternRuleNode>(&declaration);
               return node != nullptr && node->is_stdlib && node->resolved_rule_id == rule;
           });
}

RenderServices handler_services(const DecoratedProgram& program, const HandlerNode& handler) {
    if (handler.implementation != HandlerImplementationKind::External) {
        return {};
    }
    const auto rule  = make_canonical_id(handler.identity.rule);
    const auto found = std::ranges::find(kStdlibServiceUses, rule, &ServiceUse::rule);
    if (found != kStdlibServiceUses.end()) {
        return found->services;
    }
    // Host code behind a graphics contract may submit to any service.
    const bool native_renderer =
        handler.contract.effects.contains("graphics") && !is_stdlib_extern_rule(program, handler.identity.rule);
    return native_renderer ? kEveryService : RenderServices{};
}

// A model handle reaches the model store through a renderer or a query such as its bounds.
bool declares_model_asset(const DecoratedProgram& program) {
    return program.ast != nullptr && std::ranges::any_of(program.ast->declarations, [](const auto& declaration) {
               const auto* asset = std::get_if<AssetDeclNode>(&declaration);
               return asset != nullptr && asset->asset_kind == AssetKind::Model;
           });
}

struct ServiceFrame {
    bool RenderServices::* selected;
    std::string_view begin;
    std::string_view flush;
    std::string_view release;
};

// In flush order: lighting goes last, since the other flushes read its lights.
constexpr std::array kServiceFrames{
    ServiceFrame{&RenderServices::voxels, "begin_voxel_frame", "flush_voxels", "release_voxels"},
    ServiceFrame{&RenderServices::meshes, "begin_mesh_frame", "flush_meshes", "release_meshes"},
    ServiceFrame{&RenderServices::models, "begin_model_frame", "flush_models", "release_models"},
    ServiceFrame{&RenderServices::text_3d, "begin_text_3d_frame", "flush_text_3d", "release_text_3d"},
    ServiceFrame{&RenderServices::lighting, "begin_lighting_frame", "flush_lighting", "release_lighting"},
};

void emit_frame_function(std::ostringstream& out,
                         const RenderServices& services,
                         std::string_view name,
                         std::string_view ServiceFrame::* call,
                         std::string_view first,
                         std::string_view last) {
    out << "void " << name << "() noexcept {\n";
    if (!first.empty()) {
        out << "    " << first << "();\n";
    }
    for (const auto& frame : kServiceFrames) {
        if (services.*frame.selected) {
            out << "    " << frame.*call << "();\n";
        }
    }
    if (!last.empty()) {
        out << "    " << last << "();\n";
    }
    out << "}\n\n";
}

}  // namespace

std::string emit_render_frame_functions(const RenderServices& services) {
    std::ostringstream out;
    out << "// ── Render Frame ─────────────────────────────────────────────────────\n\n";
    out << "namespace cactus::runtime::entt_backend {\n\n";
    emit_frame_function(out, services, "generated_begin_render", &ServiceFrame::begin, "begin_flat_render_frame", "");
    emit_frame_function(out, services, "generated_flush_render_services", &ServiceFrame::flush, "", "");
    out << "void generated_end_render() noexcept {\n";
    out << "    generated_flush_render_services();\n";
    out << "    end_flat_render_frame();\n";
    out << "}\n\n";
    emit_frame_function(
        out, services, "generated_release_render", &ServiceFrame::release, "", "release_flat_render_resources");
    out << "}  // namespace cactus::runtime::entt_backend\n\n";
    return out.str();
}

RenderServices select_render_services(const DecoratedProgram& program) {
    RenderServices services;
    for (const auto& handler : program.execution_graph.handlers) {
        if (!std::ranges::contains(program.reachability.unreachable_handlers, handler.identity)) {
            add(services, handler_services(program, handler));
        }
    }
    services.models = services.models || declares_model_asset(program);
    // Meshes, models and voxels draw with the lit shader.
    services.lighting = services.lighting || services.meshes || services.models || services.voxels;
    return services;
}

}  // namespace cactus
