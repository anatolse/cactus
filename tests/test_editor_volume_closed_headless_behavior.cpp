#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "editor_session.hpp"

#include <catch2/catch_test_macros.hpp>

using cactus_editor_test::Session;
using Lens = cactus_gen::stdlib::camera::volume::Camera;

TEST_CASE("A game that starts with the editor closed shows none of it", "[editor][volume]") {
    Session session;
    CHECK_FALSE(session.state().active);
    CHECK(session.open_views() == 0);
    for (const auto [entity, node] : session.registry.view<cactus_gen::stdlib::ui::Node, cactus_gen::stdlib::editor::Overlay>().each()) {
        CHECK_FALSE(node.visible);
    }
}

TEST_CASE("A game without a camera gets a default one in edit mode", "[editor][volume]") {
    Session session;
    session.press(KEY_F1);
    CHECK(session.open_views() == 1);
    CHECK(session.registry.view<Lens>().size() == 1);
    session.press(KEY_F1);
    CHECK(session.registry.view<Lens>().size() == 0);
    CHECK(session.open_views() == 0);
}
