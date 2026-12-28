// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "editor_session.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

namespace {

namespace game = cactus_gen::volume_session;
namespace tv   = cactus_gen::stdlib::transform::volume;
using cactus_editor_test::kPaletteButton;
using cactus_editor_test::Session;
using Rig    = cactus_gen::stdlib::editor::volume::Rig;
using Lens = cactus_gen::stdlib::camera::volume::Camera;

constexpr Vector2 kMiddle{.x = 400.0F, .y = 300.0F};
constexpr Vector2 kSide{.x = 550.0F, .y = 300.0F};
constexpr Vector2 kLockedSide{.x = 250.0F, .y = 300.0F};
constexpr Vector2 kSky{.x = 400.0F, .y = 5.0F};

int selected_id(Session& session) {
    const auto selected = session.selected();
    return selected.size() == 1 ? session.registry.get<game::Name>(selected.front()).id : 0;
}

Vector3 position(Session& session, entt::entity entity) {
    return session.registry.get<tv::WorldTransform>(entity).position;
}

entt::entity rig(Session& session) {
    return session.registry.view<Rig>().front();
}

}  // namespace

TEST_CASE("The 3D editor opens on the game's own view", "[editor][volume]") {
    Session session;
    CHECK(session.open_views() == 1);
    CHECK(session.registry.get<Lens>(rig(session)).fov_y == 90.0F);
    CHECK(position(session, rig(session)).y == Catch::Approx(7.0F).margin(0.01));
    CHECK(position(session, rig(session)).z == Catch::Approx(10.0F).margin(0.01));
}

TEST_CASE("A click in space selects the nearest thing on the line of sight", "[editor][volume]") {
    Session session;
    session.click(kMiddle);
    CHECK(selected_id(session) == 1);
    session.click(kLockedSide);
    CHECK(selected_id(session) == 0);
    session.click(kSide);
    CHECK(selected_id(session) == 4);
    session.click(kSky);
    CHECK(session.selected().empty());
}

TEST_CASE("A drag in space keeps the height", "[editor][volume]") {
    Session session;
    session.press(KEY_W);
    const auto from = GENERATE(kMiddle, kSide);
    session.mouse_down(from);
    REQUIRE(session.selected().size() == 1);
    const auto picked = session.selected().front();
    const auto before = position(session, picked);

    session.mouse_move(Vector2{.x = from.x + 60.0F, .y = from.y}, Vector2{.x = 60.0F, .y = 0.0F});
    session.frame();
    CHECK(position(session, picked).x == Catch::Approx(before.x + 1.6F).margin(0.01));
    CHECK(position(session, picked).y == Catch::Approx(before.y));

    const auto moved = position(session, picked);
    session.mouse_move(kSky, Vector2{.x = kSky.x - from.x - 60.0F, .y = kSky.y - from.y});
    session.mouse_up();
    CHECK(position(session, picked).x == Catch::Approx(moved.x));
    CHECK(position(session, picked).z == Catch::Approx(moved.z));
}

TEST_CASE("The palette places on the ground and not in the sky", "[editor][volume]") {
    Session session;
    session.click(kPaletteButton[0]);
    const auto before = session.registry.view<tv::WorldTransform>().size();
    session.click(kSky);
    CHECK(session.registry.view<tv::WorldTransform>().size() == before);
    session.click(kMiddle);
    CHECK(session.registry.view<tv::WorldTransform>().size() == before + 1);
    REQUIRE(session.selected().size() == 1);
    const auto at = position(session, session.selected().front());
    CHECK(at.x == Catch::Approx(0.0F).margin(0.01));
    CHECK(at.y == Catch::Approx(0.0F).margin(0.01));
    CHECK(at.z == Catch::Approx(-1.42F).margin(0.02));
}

TEST_CASE("The 3D editor's camera turns, comes closer and frames", "[editor][volume]") {
    Session session;
    const auto start = position(session, rig(session));
    session.mouse_down(kMiddle, MOUSE_BUTTON_RIGHT);
    session.mouse_move(Vector2{.x = 460.0F, .y = 300.0F}, Vector2{.x = 60.0F, .y = 0.0F});
    session.mouse_up(MOUSE_BUTTON_RIGHT);
    CHECK(position(session, rig(session)).x != Catch::Approx(start.x));
    CHECK(position(session, rig(session)).y == Catch::Approx(start.y).margin(0.01));

    const auto distance = session.registry.get<Rig>(rig(session)).distance;
    session.press(KEY_EQUAL);
    CHECK(session.registry.get<Rig>(rig(session)).distance < distance);

    session.registry.emplace<cactus_gen::stdlib::editor::EditorSelected>(session.registry.view<tv::LocalTransform>().front());
    session.press(KEY_F);
    CHECK(session.registry.get<Rig>(rig(session)).focus.x == Catch::Approx(4.0F));
}

TEST_CASE("Closing the 3D editor gives the game its view and its controls", "[editor][volume]") {
    Session session;
    const auto shots = [&] { return session.registry.get<game::Session>(session.registry.view<game::Session>().front()).shots; };
    session.click(kSky);
    CHECK(shots() == 0);
    session.press(KEY_F1);
    CHECK(session.open_views() == 1);
    CHECK(session.registry.view<Lens>().size() == 1);
    CHECK(session.palette_size() == 0);
    session.click(kSky);
    CHECK(shots() == 1);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
