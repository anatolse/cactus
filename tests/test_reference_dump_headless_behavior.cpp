// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include <catch2/catch_test_macros.hpp>

namespace {

namespace backend = cactus::runtime::entt_backend;

std::string dump_after_one_frame() {
    entt::registry registry;
    const backend::EntityRanks ranks(registry);
    backend::reference_diff_start(registry);
    backend::reference_diff_frame(registry, 1.0F / 60.0F);
    return backend::reference_diff_dump(registry, ranks);
}

}  // namespace

TEST_CASE("The native dump writes ranks, exact floats, an enum, a stale handle and a delayed entry",
          "[reference-diff]") {
    CHECK(dump_after_one_frame() ==
          "#1\n"
          "#1 std.core.KeepOnLoad\n"
          "#1 std.core.Pace.scale = 0x1p+0\n"
          "#3\n"
          "#3 reference_dump.Holder.target = #2 stale\n"
          "#3 reference_dump.Holder.level = 0x1.99999ap-4\n"
          "#3 reference_dump.Holder.mood = reference_dump.Mood.Angry\n"
          "#3 reference_dump.Holder.hits = 3\n"
          "delayed std.core.tick: reference_dump.Knock() -> #3\n");
}

TEST_CASE("Two starts in one process give equal dumps", "[reference-diff]") {
    CHECK(dump_after_one_frame() == dump_after_one_frame());
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
