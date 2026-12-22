// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include <catch2/catch_test_macros.hpp>

namespace backend = cactus::runtime::entt_backend;

TEST_CASE("The native dump writes an asset handle as its declaration's name", "[reference-diff]") {
    entt::registry registry;
    const backend::EntityRanks ranks(registry);
    backend::reference_diff_start(registry);
    backend::reference_diff_frame(registry, 1.0F / 60.0F);
    const auto dump = backend::reference_diff_dump(registry, ranks);
    INFO(dump);
    CHECK(dump.contains("reference_dump_assets.Badge.icon = asset reference_dump_assets.Stone\n"));
    CHECK(dump.contains("reference_dump_assets.Badge.spare = none\n"));
    CHECK(dump.contains("reference_dump_assets.Badge.shown = asset reference_dump_assets.Stone\n"));
    CHECK(dump.contains("reference_dump_assets.Badge.same = true\n"));
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
