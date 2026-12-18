// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "backends/cpp-entt/cpp_entt_codegen.hpp"
#include "frontend/cost_report.hpp"

#include "linked_program.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using cactus::CppEnttCodegen;

namespace {

constexpr auto kDrawLines = "std.render.shapes.DrawLines";

struct Generated {
    std::string code;
    std::string explanation;
};

struct Schedules {
    bool trace_rules    = false;
    bool contract_audit = false;
};

Generated generate(const std::filesystem::path& source,
                   const std::string& module,
                   const std::string& build,
                   Schedules schedules = {}) {
    cactus_test::ProgramPipeline pipeline(std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "codegen_reachable_rendering" /
                                          build);
    auto linked = pipeline.link(std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / source);
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    linked.program->module_name    = module;
    linked.program->trace_rules    = schedules.trace_rules;
    linked.program->contract_audit = schedules.contract_audit;
    const auto explanation         = cactus::explain_rule(*linked.program, kDrawLines);
    return {.code = CppEnttCodegen::generate(*linked.program), .explanation = explanation.value_or("")};
}

// The handler lists the linearization harness shuffles.
std::vector<std::string> linearized_handler_lists(const std::string& code) {
    std::vector<std::string> lists;
    std::istringstream lines(code);
    for (std::string line; std::getline(lines, line);) {
        if (line.contains("kLinearizationHandlers{{")) {
            lists.push_back(line);
        }
    }
    return lists;
}

// The text of a generated function, from its signature to its closing brace.
std::string function_body(const std::string& code, const std::string& signature) {
    const auto start = code.find(signature);
    if (start == std::string::npos) {
        return {};
    }
    const auto end = code.find("\n}\n", start);
    return code.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

bool in_order(const std::string& text, std::initializer_list<std::string_view> parts) {
    std::size_t at = 0;
    for (const auto part : parts) {
        at = text.find(part, at);
        if (at == std::string::npos) {
            return false;
        }
        at += part.size();
    }
    return true;
}

// The line before each line that contains `text`.
std::vector<std::string> lines_before(const std::string& code, std::string_view text) {
    std::vector<std::string> found;
    std::istringstream lines(code);
    std::string previous;
    for (std::string line; std::getline(lines, line); previous = line) {
        if (line.contains(text)) {
            found.push_back(previous);
        }
    }
    return found;
}

constexpr std::initializer_list<std::string_view> kServiceCalls = {
    "begin_lighting_frame", "flush_lighting", "release_lighting",  "begin_mesh_frame",   "flush_meshes",
    "release_meshes",       "begin_model_frame", "flush_models",   "release_models",     "begin_voxel_frame",
    "flush_voxels",         "release_voxels",  "begin_text_3d_frame", "flush_text_3d",   "release_text_3d"};

}  // namespace

TEST_CASE("Reachable rendering: a rectangle-only program emits no line renderer", "[codegen-entt][drawing-rules]") {
    const auto generated = generate(std::filesystem::path("examples") / "blue-square" / "square.cactus", "square", "rectangles");
    CHECK(generated.explanation.contains("never runs: no reachable entity or producer starts it"));
    // The rectangle renderer keeps its shader, its batch and its call.
    CHECK(generated.code.contains("void draw_shapes_draw(entt::registry& registry)"));
    CHECK(generated.code.contains(".rule = \"DrawShapes\""));
    CHECK(generated.code.contains("::square::draw_shapes_draw(registry);"));
    // The line renderer has no body, shader, batch or call, in either schedule.
    CHECK_FALSE(generated.code.contains("draw_lines_draw"));
    CHECK_FALSE(generated.code.contains("a_row_line_end"));
    CHECK_FALSE(generated.code.contains(".rule = \"DrawLines\""));
    for (const auto& line : linearized_handler_lists(generated.code)) {
        CHECK_FALSE(line.contains("DrawLines"));
    }
}

TEST_CASE("Reachable rendering: traced and audited schedules call no line renderer", "[codegen-entt][drawing-rules]") {
    const auto generated = generate(std::filesystem::path("examples") / "blue-square" / "square.cactus",
                                    "square",
                                    "traced",
                                    {.trace_rules = true, .contract_audit = true});
    CHECK(generated.code.contains("::square::draw_shapes_draw(registry);"));
    CHECK_FALSE(generated.code.contains("draw_lines_draw"));
    CHECK_FALSE(generated.code.contains("a_row_line_end"));
}

TEST_CASE("Reachable rendering: a program with lines keeps the line renderer", "[codegen-entt][drawing-rules]") {
    const auto generated = generate(std::filesystem::path("examples") / "stdlib-fixtures" / "flat_renderers.cactus",
                                    "flat_renderers",
                                    "lines");
    CHECK_FALSE(generated.explanation.contains("never runs"));
    CHECK(generated.code.contains("void draw_lines_draw(entt::registry& registry)"));
    CHECK(generated.code.contains("a_row_line_end"));
    CHECK(generated.code.contains("::flat_renderers::draw_lines_draw(registry);"));
}


TEST_CASE("Reachable rendering: a line from a contracted native producer keeps the line renderer",
          "[codegen-entt][drawing-rules]") {
    auto linked = cactus_test::link_sources(std::filesystem::path(CACTUS_TEST_BINARY_DIR) /
                                                      "codegen_reachable_rendering" / "native_producer",
                                                  {{"producer",
                                                    "module producer\n"
                                                    "use std.core as core\n"
                                                    "use std.render.shapes as shapes\n"
                                                    "use std.transform.flat as tf\n"
                                                    "pub template Segment():\n"
                                                    "    tf.WorldTransform\n"
                                                    "    shapes.Line:\n"
                                                    "        end = vec2(1.0, 0.0)\n"
                                                    "extern rule Producer:\n"
                                                    "    on core.tick:\n"
                                                    "        commands:\n"
                                                    "            spawn Segment\n"}},
                                                  "producer");
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    linked.program->module_name = "producer";
    const auto explanation      = cactus::explain_rule(*linked.program, kDrawLines);
    REQUIRE(explanation.has_value());
    CHECK_FALSE(explanation->contains("never runs"));
    const auto code = CppEnttCodegen::generate(*linked.program);
    CHECK(code.contains("void draw_lines_draw(entt::registry& registry)"));
    CHECK(code.contains("::producer::draw_lines_draw(registry);"));
}
TEST_CASE("Reachable rendering: a flat program drives only the flat frame", "[codegen-entt][render-services]") {
    const auto code =
        generate(std::filesystem::path("examples") / "blue-square" / "square.cactus", "square", "flat_frame").code;
    CHECK(in_order(function_body(code, "void generated_begin_render()"), {"begin_flat_render_frame();"}));
    CHECK(in_order(function_body(code, "void generated_end_render()"), {"end_flat_render_frame();"}));
    CHECK(in_order(function_body(code, "void generated_release_render()"), {"release_flat_render_resources();"}));
    CHECK(code.contains("cactus::runtime::entt_backend::generated_release_render();"));
    // The viewport flush stays, empty, so the frame code is the same for every program.
    CHECK(function_body(code, "void generated_flush_render_services()") ==
          "void generated_flush_render_services() noexcept {");
    for (const auto call : kServiceCalls) {
        INFO(call);
        CHECK_FALSE(code.contains(call));
    }
    // The full-service entry points stay out of a standalone program.
    CHECK_FALSE(code.contains("begin_render_frame"));
    CHECK_FALSE(code.contains("end_render_frame"));
    CHECK_FALSE(code.contains("release_render_resources"));
}

TEST_CASE("Reachable rendering: a mixed program calls its services in frame order", "[codegen-entt][render-services]") {
    const auto code = generate(std::filesystem::path("examples") / "stdlib-fixtures" / "viewport_selection_volume.cactus",
                               "viewport_selection_volume",
                               "mixed_frame")
                          .code;
    CHECK(in_order(function_body(code, "void generated_begin_render()"),
                   {"begin_flat_render_frame();",
                    "begin_mesh_frame();",
                    "begin_model_frame();",
                    "begin_text_3d_frame();",
                    "begin_lighting_frame();"}));
    const auto flush = function_body(code, "void generated_flush_render_services()");
    CHECK(in_order(flush, {"flush_meshes();", "flush_models();", "flush_text_3d();", "flush_lighting();"}));
    CHECK(in_order(function_body(code, "void generated_end_render()"),
                   {"generated_flush_render_services();", "end_flat_render_frame();"}));
    CHECK(in_order(function_body(code, "void generated_release_render()"),
                   {"release_meshes();",
                    "release_models();",
                    "release_text_3d();",
                    "release_lighting();",
                    "release_flat_render_resources();"}));
    // Each viewport draws its queued world content before its scissor closes.
    const auto closes = lines_before(code, "end_viewport_draw();");
    CHECK_FALSE(closes.empty());
    for (const auto& line : closes) {
        CHECK(line.contains("generated_flush_render_services();"));
    }
    // No voxel is reachable, so the voxel service stays out.
    CHECK_FALSE(code.contains("begin_voxel_frame"));
    CHECK_FALSE(code.contains("flush_voxels"));
    CHECK_FALSE(code.contains("release_voxels"));
}

TEST_CASE("Reachable rendering: a drawing rule draws queued world content first", "[codegen-entt][render-services]") {
    auto linked = cactus_test::link_sources(std::filesystem::path(CACTUS_TEST_BINARY_DIR) /
                                                "codegen_reachable_rendering" / "mixed_drawing",
                                            {{"mixed",
                                              "module mixed\n"
                                              "use std.math.quat as quat\n"
                                              "use std.transform.flat as tf\n"
                                              "use std.transform.volume as tv\n"
                                              "use std.render.shapes as shapes\n"
                                              "use std.render.meshes as meshes\n"
                                              "asset Cube: mesh = \"models/cube.mesh\"\n"
                                              "asset Paint: material = \"materials/paint.mat\"\n"
                                              "entity Crate:\n"
                                              "    tv.WorldTransform:\n"
                                              "        rotation = quat.identity()\n"
                                              "    meshes.Renderer:\n"
                                              "        mesh = Cube\n"
                                              "        material = Paint\n"
                                              "entity Box:\n"
                                              "    tf.WorldTransform\n"
                                              "    shapes.Shape:\n"
                                              "        type = shapes.ShapeType.Rectangle\n"
                                              "        size = vec2(4.0, 4.0)\n"}},
                                            "mixed");
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    linked.program->module_name = "mixed";
    const auto code             = CppEnttCodegen::generate(*linked.program);
    // The shader source inside the function has its own closing braces, so read on from its start.
    const auto draw_shapes = code.find("void draw_shapes_draw(entt::registry& registry)");
    REQUIRE(draw_shapes != std::string::npos);
    const auto flush = code.find("generated_flush_render_services();", draw_shapes);
    const auto begin = code.find("begin_drawing_rule(", draw_shapes);
    CHECK(flush < begin);
    CHECK(code.find('\n', flush) + 1 == code.rfind('\n', begin) + 1);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
