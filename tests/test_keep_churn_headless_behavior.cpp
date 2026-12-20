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

namespace game = cactus_gen::keep_churn;

TEST_CASE("keep churn: the seeded driver keeps changing every trait keep", "[runtime][rule-keep][churn]") {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    const auto& log  = [&]() -> const game::Log& {
        return registry.get<game::Log>(cactus_gen::detail::generated_named_slots().keep_churn.Journal);
    };
    const auto facts = [&] {
        std::string text;
        for (const auto [unit, data] : registry.view<game::Unit>().each()) {
            text += std::to_string(data.id) + (registry.all_of<game::Low>(unit) ? "L" : "") +
                    (registry.all_of<game::Near>(unit) ? "N" : "") + " ";
        }
        for (const auto [zone, data] : registry.view<game::Zone>().each()) {
            const auto* crowd = registry.try_get<game::Crowd>(zone);
            text += std::to_string(data.id) + ":" + (crowd != nullptr ? std::to_string(crowd->n) : "-") +
                    (registry.all_of<game::Quiet>(zone) ? "Q" : "") + " ";
        }
        return text;
    };
    std::set<std::string> seen;
    const auto before = cactus::runtime::entt_backend::perf_counters();
    for (int frame = 0; frame < 120; ++frame) {
        cactus_headless_test::drive_frame(registry);
        seen.insert(facts());
    }
    CHECK(seen.size() > 20);
    const auto& after = cactus::runtime::entt_backend::perf_counters();
    // Keep runs that evaluated only what changed.
    CHECK(after.keep_runs - before.keep_runs > after.whole_keep_runs - before.whole_keep_runs);
    CHECK(log().adds > 10);
    CHECK(log().removes > 10);
    CHECK_FALSE(registry.view<game::Quiet>().empty());
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
