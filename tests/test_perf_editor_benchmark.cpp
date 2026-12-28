// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

#include <catch2/benchmark/catch_benchmark.hpp>

#include <cstdint>

namespace {

namespace game   = cactus_gen::perf_editor;
namespace editor = cactus_gen::stdlib::editor;

constexpr int kSize = 5000;
// The one rule per editor task that a frame runs with no entity to edit.
constexpr std::uint64_t kEditorRows = 16;

// Times are O3 measurements x 1.5.
constexpr cactus_perf::TimeLimits kOpenTimes{.base_ms = 1.0, .growth = 2.6};

struct World {
    entt::registry registry;

    World(int size, bool open) {
        const auto& slots = cactus_gen::detail::generated_named_slots();
        cactus_perf::load_sized(registry, [&](entt::registry& reg) {
            reg.get<game::Board>(slots.perf_editor.Field).size                = size;
            reg.get<editor::EditorState>(slots.stdlib.editor.Editor).active = open;
        });
        for (int frame = 0; frame < 3; ++frame) {
            tick();
        }
    }

    void tick() { cactus_headless_test::drive_frame(registry); }
};

}  // namespace

TEST_CASE("perf: a closed editor does no work per entity", "[perf][editor]") {
    World base(kSize, false);
    World twice(2 * kSize, false);
    const auto small = cactus_perf::work_of([&] { base.tick(); });
    const auto large = cactus_perf::work_of([&] { twice.tick(); });
    CHECK(small.handler_rows <= kEditorRows);
    CHECK(large.handler_rows == small.handler_rows);
    CHECK(large.domain_rows == small.domain_rows);
    CHECK(large.candidates == small.candidates);
    CHECK(small.projections <= kEditorRows);
    CHECK(large.projections == small.projections);
    CHECK(large.commands == small.commands);
    CHECK(large.component_moves == small.component_moves);
}

TEST_CASE("perf: an open editor measures each object once a frame", "[perf][editor]") {
    World world(kSize, true);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.projections <= kSize + kEditorRows);
    CHECK(work.handler_rows >= kSize);
    CHECK(work.handler_rows <= kSize + kEditorRows);
}

TEST_CASE("perf: an open editor stays within its frame time", "[perf][editor][time]") {
    cactus_perf::skip_unless_timed();
    World base(kSize, true);
    World twice(2 * kSize, true);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kOpenTimes);
    BENCHMARK("open editor frame, 5000 shapes") {
        base.tick();
    };
    World closed(kSize, false);
    BENCHMARK("closed editor frame, 5000 shapes") {
        closed.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
