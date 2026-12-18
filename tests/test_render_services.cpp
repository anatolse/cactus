// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "backends/cpp-entt/render_services.hpp"

#include "linked_program.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

using cactus::RenderServices;

namespace {

const std::filesystem::path kBuild = std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "render_services";

RenderServices services_of_source(const std::string& name, const std::string& body) {
    const auto linked = cactus_test::link_sources(kBuild / name,
                                                  {{name,
                                                    "module " + name +
                                                        "\n"
                                                        "use std.core as core\n"
                                                        "use std.math.quat as quat\n"
                                                        "use std.transform.flat as tf\n"
                                                        "use std.transform.volume as tv\n"
                                                        "use std.render.shapes as shapes\n"
                                                        "use std.render.meshes as meshes\n"
                                                        "use std.render.models as models\n"
                                                        "use std.render.text as text\n"
                                                        "use std.voxel.volume as voxel\n" +
                                                        body}},
                                                  name);
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    return cactus::select_render_services(*linked.program);
}

RenderServices services_of_file(const std::filesystem::path& source, const std::string& build) {
    cactus_test::ProgramPipeline pipeline(kBuild / build);
    const auto linked = pipeline.link(std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / source);
    INFO(linked.describe());
    REQUIRE_FALSE(linked.has_errors());
    return cactus::select_render_services(*linked.program);
}

constexpr auto kRectangle = "entity Box:\n"
                            "    tf.WorldTransform\n"
                            "    shapes.Shape:\n"
                            "        type = shapes.ShapeType.Rectangle\n"
                            "        size = vec2(4.0, 4.0)\n";

constexpr auto kMeshAssets = "asset Cube: mesh = \"models/cube.mesh\"\n"
                             "asset Paint: material = \"materials/paint.mat\"\n";

}  // namespace

TEST_CASE("Render services: a flat game selects no 3D service", "[render-services]") {
    CHECK(services_of_file(std::filesystem::path("examples") / "blue-square" / "square.cactus", "flat") ==
          RenderServices{});
}

TEST_CASE("Render services: importing the 3D modules alone selects nothing", "[render-services]") {
    const auto services = services_of_source("imports_only", kRectangle);
    CHECK(services == RenderServices{});
    CHECK_FALSE(services.any());
}

TEST_CASE("Render services: a lit mesh needs meshes and lighting", "[render-services]") {
    const auto services = services_of_source("lit_mesh",
                                             std::string(kMeshAssets) +
                                                 "entity Crate:\n"
                                                 "    tv.WorldTransform:\n"
                                                 "        rotation = quat.identity()\n"
                                                 "    meshes.Renderer:\n"
                                                 "        mesh = Cube\n"
                                                 "        material = Paint\n"
                                                 "entity Lamp:\n"
                                                 "    tv.WorldTransform:\n"
                                                 "        rotation = quat.identity()\n"
                                                 "    meshes.PointLight\n");
    CHECK(services == RenderServices{.lighting = true, .meshes = true});
}

TEST_CASE("Render services: a light alone needs only lighting", "[render-services]") {
    const auto services = services_of_source("light_only",
                                             "entity Sun:\n"
                                             "    meshes.DirectionalLight\n");
    CHECK(services == RenderServices{.lighting = true});
}

TEST_CASE("Render services: an animated model spawned later needs models and lighting", "[render-services]") {
    const auto services = services_of_source("late_model",
                                             "asset Robot: model = \"art/robot.glb\"\n"
                                             "trait Clock:\n"
                                             "    var ticks: int = 0\n"
                                             "single trait Hero\n"
                                             "entity Time:\n"
                                             "    Clock\n"
                                             "template Walker():\n"
                                             "    Hero\n"
                                             "    tv.WorldTransform:\n"
                                             "        rotation = quat.identity()\n"
                                             "    models.ModelRenderer:\n"
                                             "        model = Robot\n"
                                             "    models.ModelAnimator\n"
                                             "rule Count:\n"
                                             "    each: Clock as c\n"
                                             "    on core.tick:\n"
                                             "        c.ticks += 1\n"
                                             "rule Arrive:\n"
                                             "    after: Count\n"
                                             "    when: Time[Clock].ticks == 3\n"
                                             "    on core.tick:\n"
                                             "        spawn Walker()\n");
    CHECK(services == RenderServices{.lighting = true, .models = true});
}

TEST_CASE("Render services: a model asset asked for its size needs models", "[render-services]") {
    const auto services = services_of_source("model_query",
                                             "asset Robot: model = \"art/robot.glb\"\n"
                                             "trait Size:\n"
                                             "    var extent: vec3 = vec3(0.0, 0.0, 0.0)\n"
                                             "entity Probe:\n"
                                             "    Size\n"
                                             "rule Measure:\n"
                                             "    each: Size as s\n"
                                             "    on core.tick:\n"
                                             "        s.extent = models.bounds_size(Robot)\n");
    CHECK(services == RenderServices{.lighting = true, .models = true});
}

TEST_CASE("Render services: voxel terrain needs voxels and lighting", "[render-services]") {
    const auto services =
        services_of_file(std::filesystem::path("examples") / "stdlib-fixtures" / "voxel_rendering.cactus", "voxels");
    CHECK(services.voxels);
    CHECK(services.lighting);
    CHECK_FALSE(services.models);
    CHECK_FALSE(services.text_3d);
}

TEST_CASE("Render services: a volume label needs 3D text", "[render-services]") {
    const auto services = services_of_source("label_3d",
                                             "entity Sign:\n"
                                             "    tv.WorldTransform:\n"
                                             "        rotation = quat.identity()\n"
                                             "    text.TextLabel:\n"
                                             "        text = \"hi\"\n");
    CHECK(services == RenderServices{.text_3d = true});
}

TEST_CASE("Render services: a flat label needs no 3D text", "[render-services]") {
    const auto services = services_of_source("label_2d",
                                             "entity Sign:\n"
                                             "    tf.WorldTransform\n"
                                             "    text.TextLabel:\n"
                                             "        text = \"hi\"\n");
    CHECK(services == RenderServices{});
}

TEST_CASE("Render services: a mesh from a contracted native producer needs meshes", "[render-services]") {
    const auto services = services_of_source("native_mesh",
                                             std::string(kMeshAssets) +
                                                 "pub template Crate():\n"
                                                 "    tv.WorldTransform:\n"
                                                 "        rotation = quat.identity()\n"
                                                 "    meshes.Renderer:\n"
                                                 "        mesh = Cube\n"
                                                 "        material = Paint\n"
                                                 "extern rule Producer:\n"
                                                 "    on core.tick:\n"
                                                 "        commands:\n"
                                                 "            spawn Crate\n");
    CHECK(services == RenderServices{.lighting = true, .meshes = true});
}

TEST_CASE("Render services: a native renderer keeps every service", "[render-services]") {
    const auto services = services_of_source("native_renderer",
                                             std::string(kRectangle) +
                                                 "extern rule Paint:\n"
                                                 "    on render:\n"
                                                 "        effects:\n"
                                                 "            graphics\n");
    CHECK(services ==
          RenderServices{.lighting = true, .meshes = true, .models = true, .voxels = true, .text_3d = true});
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
