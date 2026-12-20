// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>

namespace game = cactus_gen::relation_churn;
using cactus::runtime::entt_backend::relation_store;

TEST_CASE("relation churn: stored and kept rows keep changing", "[runtime][relations][churn]") {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    const auto shape = [&] {
        return std::to_string(relation_store<game::Link>(registry).size()) + "/" +
               std::to_string(relation_store<game::Close>(registry).size()) + "/" +
               std::to_string(relation_store<game::Back>(registry).size()) + "/" +
               std::to_string(relation_store<game::Best>(registry).size());
    };
    std::set<std::string> seen;
    const auto before = cactus::runtime::entt_backend::perf_counters();
    bool shed = false;
    for (int frame = 0; frame < 120; ++frame) {
        cactus_headless_test::drive_frame(registry);
        seen.insert(shape());
        shed = shed || !registry.view<game::Spare>().empty();
    }
    CHECK(seen.size() > 20);
    const auto& after = cactus::runtime::entt_backend::perf_counters();
    // Keep runs that evaluated only what changed.
    CHECK(after.keep_runs - before.keep_runs > after.whole_keep_runs - before.whole_keep_runs);
    CHECK(shed);
    CHECK(relation_store<game::Back>(registry).size() > 0);
    CHECK(relation_store<game::Best>(registry).size() > 0);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
