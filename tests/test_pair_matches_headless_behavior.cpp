#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>

namespace {
namespace game = cactus_gen::pair_matches_runtime;

using Row = std::array<int, 3>;  // Root, Kid, Leaf

struct Frame {
    Row plain;
    Row folded;
    Row depth;
};
}  // namespace

TEST_CASE("a match on a pair binding follows the optional traits of its entity", "[headless][pair-relations]") {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    const auto& named = cactus_gen::detail::generated_named_slots().pair_matches_runtime;
    const auto row    = [&](auto field) {
        return Row{registry.get<game::Unit>(named.Root).*field, registry.get<game::Unit>(named.Kid).*field,
                   registry.get<game::Unit>(named.Leaf).*field};
    };
    const std::array frames{
        Frame{.plain = {305, -95, -95}, .folded = {6, 3, 3}, .depth = {0, 1, 2}},
        Frame{.plain = {305, 705, -95}, .folded = {6, 10, 3}, .depth = {0, 8, 9}},
        Frame{.plain = {-101, 699, -101}, .folded = {3, 10, 3}, .depth = {0, 8, 9}},
        Frame{.plain = {-101, -101, -101}, .folded = {3, 3, 3}, .depth = {0, 1, 2}},
    };
    for (std::size_t frame = 0; frame < frames.size(); ++frame) {
        CAPTURE(frame);
        cactus_headless_test::drive_frame(registry);
        CHECK(row(&game::Unit::plain) == frames.at(frame).plain);
        CHECK(row(&game::Unit::folded) == frames.at(frame).folded);
        CHECK(row(&game::Unit::depth) == frames.at(frame).depth);
    }
}
