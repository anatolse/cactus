// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#ifndef CACTUS_INCREMENTAL_CHECK
#error "this test runs every skipped or narrowed handler in check mode"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <tuple>
#include <utility>

namespace {

namespace game    = cactus_gen::field_folds;
namespace backend = cactus::runtime::entt_backend;

// Each marker by id: its color, visibility and glow; each lamp by id: its level and what its reader
// saw; each flag by id: its color and visibility.
struct Picture {
    std::map<int, std::tuple<float, float, float, bool, float>> marks;
    std::map<int, std::tuple<int, int>> lamps;
    std::map<int, std::tuple<float, float, float, bool>> flags;

    friend bool operator==(const Picture&, const Picture&) = default;
};

struct World {
    entt::registry registry;
    bool incremental = true;

    explicit World(bool incremental_handlers) : incremental(incremental_handlers) {
        in_mode([&] { cactus_headless_test::init_and_load(registry); });
        tick();
        tick();
    }

    void in_mode(const std::function<void()>& step) const {
        auto& enabled     = backend::incremental_runs_enabled();
        const bool before = enabled;
        enabled           = incremental;
        step();
        enabled = before;
    }

    // One frame; returns the handler rows it ran.
    std::uint64_t tick() {
        const auto before = backend::perf_counters().handler_rows;
        in_mode([&] { cactus_headless_test::drive_frame(registry); });
        return backend::perf_counters().handler_rows - before;
    }

    template <typename Trait>
    entt::entity find(int id) {
        for (const auto [entity, value] : registry.view<Trait>().each()) {
            if (value.id == id) {
                return entity;
            }
        }
        FAIL("no entity with id " << id);
        return entt::null;
    }

    Picture picture() {
        Picture result;
        for (const auto [entity, mark, glow] : registry.view<game::Mark, game::Glow>().each()) {
            result.marks.emplace(mark.id, std::tuple{mark.color.r, mark.color.g, mark.color.b, mark.visible, glow.level});
        }
        for (const auto [entity, lamp] : registry.view<game::Lamp>().each()) {
            result.lamps.emplace(lamp.id, std::tuple{lamp.level, lamp.seen});
        }
        for (const auto [entity, mark] : registry.view<game::Mark, game::Beacon>().each()) {
            result.flags.emplace(mark.id, std::tuple{mark.color.r, mark.color.g, mark.color.b, mark.visible});
        }
        return result;
    }

    const game::Mark& mark(int id) {
        return registry.get<game::Mark>(find<game::Mark>(id));
    }
};

// The same steps in a world whose handlers run incrementally and one whose handlers always run whole.
struct Twins {
    World incremental{true};
    World full{false};

    // Runs `change` on each world, then one frame; returns the incremental world's handler rows.
    std::uint64_t step(const std::function<void(World&)>& change) {
        change(full);
        full.tick();
        change(incremental);
        const auto rows = incremental.tick();
        CHECK(incremental.picture() == full.picture());
        return rows;
    }

    std::uint64_t tick() {
        return step([](World&) {});
    }
};

template <typename Event>
void inject(const Event& event) {
    backend::generated_inject_external_event(event);
}

}  // namespace

// Markers 0..5 sit on tiles 0..5. Red owns 0, 2 and 4; tile 0 is a room; 0, 1 and 2 are known.
// Every marker rule below is one fold: TileColors, OwnerColors and RoomColors write the color,
// and HideAll, ShowKnown and RoomColors write the visibility.

TEST_CASE("field folds: a quiet frame runs no rule", "[field-folds]") {
    Twins twins;
    CHECK(twins.tick() == 0);
    CHECK(twins.incremental.mark(0).visible);
    CHECK_FALSE(twins.incremental.mark(3).visible);
}

TEST_CASE("field folds: a change under the owner layer runs only its marker", "[field-folds]") {
    Twins twins;
    const auto glow_before = std::get<4>(twins.incremental.picture().marks.at(2));
    const auto rows        = twins.step([](World& world) {
        inject(game::SetKindEvent{.tile = world.find<game::Tile>(2), .kind = 3});
    });
    // TileColors, OwnerColors, HideAll and ShowKnown for marker 2. Its color does not
    // change, so Brightness runs nothing.
    CHECK(rows == 4);
    CHECK(std::get<4>(twins.incremental.picture().marks.at(2)) == glow_before);
    CHECK(twins.tick() == 0);
}

TEST_CASE("field folds: leaving the owner layer brings back the tile color", "[field-folds]") {
    Twins twins;
    const auto rows = twins.step([](World& world) { inject(game::DisownEvent{.mark = world.find<game::Mark>(2)}); });
    // An input of the full member OwnerColors changed, so every member runs whole:
    // TileColors 6, OwnerColors 2, RoomColors 1, HideAll 8 (with the flags), ShowKnown 3, and
    // Brightness for marker 2.
    CHECK(rows == 21);
    CHECK(twins.incremental.mark(2).color.r == 0.0F);
    CHECK(twins.tick() == 0);
}

TEST_CASE("field folds: showing and hiding by a join", "[field-folds]") {
    Twins twins;
    // ShowKnown gains marker 4: TileColors, OwnerColors, HideAll and ShowKnown for it.
    CHECK(twins.step([](World& world) { inject(game::LearnEvent{.mark = world.find<game::Mark>(4)}); }) == 4);
    CHECK(twins.incremental.mark(4).visible);
    // ShowKnown loses marker 1: TileColors and HideAll for it.
    CHECK(twins.step([](World& world) { inject(game::ForgetEvent{.mark = world.find<game::Mark>(1)}); }) == 2);
    CHECK_FALSE(twins.incremental.mark(1).visible);
    CHECK(twins.tick() == 0);
}

TEST_CASE("field folds: a closed gate drops its layer", "[field-folds]") {
    Twins twins;
    const auto rows = twins.step([](World&) { inject(game::ToggleRoomsEvent{}); });
    // A gate that closes runs every member whole: TileColors 6, OwnerColors 3, HideAll 8,
    // ShowKnown 3, and Brightness for marker 0.
    CHECK(rows == 21);
    CHECK(twins.incremental.mark(0).color.r == twins.incremental.registry.get<game::Player>(
                                                   cactus_gen::detail::generated_named_slots().field_folds.Red)
                                                   .color.r);
    CHECK(twins.tick() == 0);
    // Opening it again brings the room color back.
    twins.step([](World&) { inject(game::ToggleRoomsEvent{}); });
    CHECK(twins.tick() == 0);
}

TEST_CASE("field folds: a comparison in a gate closes and opens its layer", "[field-folds]") {
    Twins twins;
    const auto set_level = [&](int level) {
        return twins.step([=](World&) { inject(game::SetLevelEvent{.level = level}); });
    };
    const auto room_red = twins.incremental.mark(0).color.r;
    // The same rows as for a gate that closes by its boolean field.
    CHECK(set_level(0) == 21);
    CHECK(twins.incremental.mark(0).color.r != room_red);
    CHECK(twins.tick() == 0);
    CHECK(set_level(1) > 0);
    CHECK(twins.incremental.mark(0).color.r == room_red);
    CHECK(twins.tick() == 0);
}

TEST_CASE("field folds: a gate that stays open runs no rule", "[field-folds]") {
    Twins twins;
    CHECK(twins.step([](World&) { inject(game::SetLevelEvent{.level = 5}); }) == 0);
}

TEST_CASE("field folds: a host write of the folded field is repaired", "[field-folds]") {
    Twins twins;
    const auto rows = twins.step([](World& world) {
        world.registry.patch<game::Mark>(world.find<game::Mark>(3), [](game::Mark& mark) { mark.color.r = 1.0F; });
    });
    // The patch changes an input of the full member OwnerColors, so every member runs whole:
    // TileColors 6, OwnerColors 3, RoomColors 1, HideAll 8, ShowKnown 3, and Brightness for marker 3.
    CHECK(rows == 22);
    CHECK(twins.incremental.mark(3).color.r == 0.0F);
    CHECK(twins.tick() == 0);
}

TEST_CASE("field folds: a reader between two writers keeps them apart", "[field-folds]") {
    Twins twins;
    twins.step([](World& world) { inject(game::BrightenEvent{.lamp = world.find<game::Lamp>(1)}); });
    twins.tick();
    // LampBase and LampTop are separate folds, so they overwrite each other on every frame, as
    // before. One changed lamp of three is past the delta cap: LampBase and LampRead run whole.
    CHECK(twins.tick() == 3 + 3 + 1);
    CHECK(twins.incremental.picture().lamps.at(1) == std::tuple{5, 10});
}

TEST_CASE("field folds: two folds of one field on entities they never share", "[field-folds]") {
    Twins twins;
    const auto lit = twins.step([](World& world) { inject(game::LightEvent{.flag = world.find<game::Mark>(10)}); });
    CHECK(std::get<0>(twins.incremental.picture().flags.at(10)) > 0.9F);
    // FlagColors and LitFlags for the flag. The marker fold, which writes no flag color, keeps its markers.
    CHECK(lit == 2);
    // The flag's new color is an outside change to the marker fold: HideAll runs the flag once.
    CHECK(twins.tick() == 1);
    CHECK(twins.tick() == 0);
}

TEST_CASE("field folds: check mode names a change hidden from the fold", "[field-folds]") {
    World world(true);
    auto& host_check  = backend::host_write_check();
    const auto before = std::exchange(host_check, nullptr);
    world.registry.get<game::Tile>(world.find<game::Tile>(1)).kind = 4;
    CHECK_THROWS_WITH(world.tick(),
                      Catch::Matchers::ContainsSubstring("fold check: rule field_folds.TileColors: field Mark.color"));
    host_check = before;
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
