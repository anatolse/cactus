// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "editor_session.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

namespace {

namespace game = cactus_gen::flat_session;
namespace tf   = cactus_gen::stdlib::transform::flat;
using cactus_editor_test::kPaletteButton;
using cactus_editor_test::Session;
using Lens = cactus_gen::stdlib::camera::flat::Camera;
using Rig    = cactus_gen::stdlib::editor::flat::Rig;
using Mode   = cactus_gen::stdlib::editor::GizmoMode;

// The window point of a world point while the camera is at the origin with zoom 64.
Vector2 on_screen(float x, float y) {
    return Vector2{.x = 400.0F + (x * 64.0F), .y = 300.0F + (y * 64.0F)};
}

std::vector<int> selected_ids(Session& session) {
    std::vector<int> ids;
    for (const auto entity : session.selected()) {
        ids.push_back(session.registry.get<game::Name>(entity).id);
    }
    return ids;
}

const Lens& eye(Session& session) {
    return session.registry.get<Lens>(session.registry.view<Rig>().front());
}

const game::Session& counters(Session& session) {
    return session.registry.get<game::Session>(session.registry.view<game::Session>().front());
}

Vector2 position(Session& session, entt::entity entity) {
    return session.registry.get<tf::WorldTransform>(entity).position;
}

}  // namespace

TEST_CASE("Edit mode opens on the game's own view", "[editor][flat]") {
    Session session;
    CHECK(session.state().active);
    CHECK(session.open_views() == 1);
    CHECK(eye(session).zoom == 64.0F);
    CHECK(session.palette_size() == 2);
}

TEST_CASE("A click selects what is drawn or solid there", "[editor][flat]") {
    Session session;
    SECTION("a shape without a collider") {
        session.click(on_screen(3.5F, 0.5F));
        CHECK(selected_ids(session) == std::vector{1});
    }
    SECTION("a collider without a picture") {
        session.click(on_screen(0.2F, 3.2F));
        CHECK(selected_ids(session) == std::vector{2});
    }
    SECTION("a sprite") {
        session.click(on_screen(0.5F, -2.5F));
        CHECK(selected_ids(session) == std::vector{3});
    }
    SECTION("the oldest of two things at one place") {
        session.click(on_screen(-2.5F, 0.5F));
        CHECK(selected_ids(session) == std::vector{10});
    }
    SECTION("nothing locked") {
        session.click(on_screen(3.5F, 3.5F));
        CHECK(selected_ids(session).empty());
    }
    SECTION("a click beside everything clears the selection") {
        session.click(on_screen(3.5F, 0.5F));
        session.click(on_screen(5.5F, 2.0F));
        CHECK(selected_ids(session).empty());
    }
}

TEST_CASE("A drag in Translate mode moves the picked entity", "[editor][flat]") {
    Session session;
    session.press(KEY_W);
    const auto drag = [&](Vector2 from) {
        session.mouse_down(from);
        session.mouse_move(Vector2{.x = from.x + 64.0F, .y = from.y - 128.0F}, Vector2{.x = 64.0F, .y = -128.0F});
        session.mouse_up();
        REQUIRE(session.selected().size() == 1);
        return session.selected().front();
    };
    SECTION("through its local transform") {
        const auto green = drag(on_screen(3.5F, 0.5F));
        CHECK(position(session, green).x == Catch::Approx(4.0F));
        CHECK(position(session, green).y == Catch::Approx(-2.0F));
        CHECK(session.registry.get<tf::LocalTransform>(green).position.x == Catch::Approx(4.0F));
    }
    SECTION("through its world transform when it has no local one") {
        const auto wall = drag(on_screen(0.2F, 3.2F));
        CHECK(position(session, wall).x == Catch::Approx(1.0F));
        CHECK(position(session, wall).y == Catch::Approx(1.0F));
    }
    SECTION("until the button is released") {
        const auto green = drag(on_screen(3.5F, 0.5F));
        session.mouse_move(on_screen(0.0F, 0.0F), Vector2{.x = 50.0F, .y = 50.0F});
        CHECK(position(session, green).x == Catch::Approx(4.0F));
    }
}

TEST_CASE("Closing edit mode ends a drag", "[editor][flat]") {
    Session session;
    session.press(KEY_W);
    session.mouse_down(on_screen(3.5F, 0.5F));
    REQUIRE(session.selected().size() == 1);
    const auto green = session.selected().front();
    session.press(KEY_F1);
    REQUIRE_FALSE(session.state().active);
    session.mouse_move(on_screen(4.5F, 0.5F), Vector2{.x = 64.0F, .y = 0.0F});
    CHECK(position(session, green).x == Catch::Approx(3.0F));
}

TEST_CASE("A drag in Select mode moves nothing", "[editor][flat]") {
    Session session;
    session.mouse_down(on_screen(3.5F, 0.5F));
    session.mouse_move(on_screen(4.5F, 0.5F), Vector2{.x = 64.0F, .y = 0.0F});
    session.mouse_up();
    REQUIRE(session.selected().size() == 1);
    CHECK(position(session, session.selected().front()).x == Catch::Approx(3.0F));
}

TEST_CASE("Mode keys do nothing while edit mode is closed", "[editor][flat]") {
    Session session;
    session.press(KEY_F1);
    session.press(KEY_W);
    CHECK(session.state().mode == Mode::Select);
}

TEST_CASE("The palette places what its button names", "[editor][flat]") {
    Session session;
    session.click(kPaletteButton[1]);
    CHECK(session.state().active_template == "Ball");
    CHECK(session.state().mode == Mode::Place);
    CHECK(session.selected().empty());

    const auto before = session.registry.view<tf::WorldTransform>().size();
    session.click(on_screen(1.0F, -1.0F));
    CHECK(session.registry.view<tf::WorldTransform>().size() == before + 1);
    REQUIRE(session.selected().size() == 1);
    CHECK(position(session, session.selected().front()).x == Catch::Approx(1.0F));
    CHECK(position(session, session.selected().front()).y == Catch::Approx(-1.0F));

    session.click(kPaletteButton[0]);
    CHECK(session.state().active_template == "Box");
    CHECK(session.registry.view<tf::WorldTransform>().size() == before + 1);
}

TEST_CASE("A click on a palette button does not reach the scene", "[editor][flat]") {
    Session session;
    session.click(kPaletteButton[0]);
    CHECK(session.selected().empty());
}

TEST_CASE("The game gets its controls when edit mode is closed", "[editor][flat]") {
    Session session;
    session.click(on_screen(5.5F, 2.0F));
    CHECK(counters(session).shots == 0);
    session.press(KEY_F1);
    CHECK_FALSE(session.state().active);
    session.click(on_screen(5.5F, 2.0F));
    CHECK(counters(session).shots == 1);
    CHECK(counters(session).faded == 1);
    CHECK(session.selected().empty());
}

TEST_CASE("Closing edit mode gives back exactly the views it paused", "[editor][flat]") {
    Session session;
    session.press(KEY_C);
    REQUIRE(session.registry.view<Lens>().size() == 4);
    CHECK(session.open_views() == 1);
    CHECK(eye(session).zoom == 64.0F);

    session.press(KEY_F1);
    CHECK(session.registry.view<Lens>().size() == 3);
    CHECK(session.palette_size() == 0);
    std::vector<float> open;
    for (const auto [entity, camera, view] :
         session.registry.view<Lens, cactus_editor_test::View>().each()) {
        if (view.active) {
            open.push_back(camera.zoom);
        }
    }
    std::ranges::sort(open);
    CHECK(open == std::vector{16.0F, 64.0F});
}

TEST_CASE("The game may switch edit mode itself", "[editor][flat]") {
    Session session;
    session.press(KEY_P);
    CHECK(session.open_views() == 1);
    CHECK(session.palette_size() == 0);
    CHECK(session.registry.view<Lens>().size() == 2);
    session.press(KEY_P);
    CHECK(session.palette_size() == 2);
    CHECK(session.registry.view<Lens>().size() == 3);
}

TEST_CASE("The editor's camera pans, zooms and frames without touching the game's", "[editor][flat]") {
    Session session;
    session.mouse_down(on_screen(0.0F, 0.0F), MOUSE_BUTTON_RIGHT);
    session.mouse_move(on_screen(1.0F, 0.0F), Vector2{.x = 64.0F, .y = 0.0F});
    session.mouse_up(MOUSE_BUTTON_RIGHT);
    CHECK(eye(session).offset.x == Catch::Approx(-1.0F));

    session.press(KEY_EQUAL);
    CHECK(eye(session).zoom == Catch::Approx(70.4F));

    session.press(KEY_F);
    CHECK(eye(session).offset.x == Catch::Approx(-1.0F));
    session.registry.emplace<cactus_gen::stdlib::editor::EditorSelected>(session.registry.view<tf::LocalTransform>().front());
    session.press(KEY_F);
    CHECK(eye(session).offset.x == Catch::Approx(3.0F));

    for (const auto [entity, camera] : session.registry.view<Lens>(entt::exclude<Rig>).each()) {
        CHECK(camera.offset.x == 0.0F);
        CHECK((camera.zoom == 64.0F || camera.zoom == 32.0F));
    }
}

TEST_CASE("A restore in edit mode reopens the editor on the new world", "[editor][flat][persistence]") {
    namespace backend = cactus::runtime::entt_backend;
    Session session;
    session.press(KEY_W);
    session.mouse_down(on_screen(3.5F, 0.5F));
    REQUIRE(session.selected().size() == 1);
    const auto snapshot = backend::generated_capture_world_snapshot(session.registry);
    const auto outcome = backend::generated_restore_world(session.registry, snapshot);
    INFO(outcome.code << ": " << outcome.message);
    REQUIRE(outcome.ok);
    session.mouse_up();

    CHECK(session.registry.view<game::Health>().size() == 1);
    CHECK(session.registry.view<cactus_editor_test::editor::Dragged>().empty());
    CHECK(session.state().active);
    CHECK(session.open_views() == 1);
    CHECK(session.palette_size() == 2);

    // The game makes its camera again, as after any restore.
    session.press(KEY_C);
    CHECK(session.open_views() == 1);
    session.press(KEY_F1);
    CHECK_FALSE(session.state().active);
    CHECK(session.open_views() == 1);
    CHECK(session.palette_size() == 0);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
