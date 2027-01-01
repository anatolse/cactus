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

namespace game = cactus_gen::perf_projected_fold;

constexpr int kSmall = 100;
constexpr int kLarge = 800;

constexpr cactus_perf::TimeLimits kTimes{.base_ms = 0.8, .growth = 2.6};

struct World {
    entt::registry registry;

    explicit World(int size) {
        cactus_perf::load_sized(registry, [&](entt::registry& reg) {
            reg.get<game::Panel>(cactus_gen::detail::generated_named_slots().perf_projected_fold.Stack).size = size;
        });
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    [[nodiscard]] bool offsets_are_sums() const {
        const auto slots = registry.view<const game::Slot>();
        int before       = 0;
        for (const auto child : cactus::runtime::entt_backend::creation_ordered(registry, slots)) {
            const auto& slot = registry.get<const game::Slot>(child);
            if (slot.offset != before) {
                return false;
            }
            before += slot.height;
        }
        return true;
    }
};

}  // namespace

TEST_CASE("perf: a fold over projected siblings updates its index in one pass", "[perf][projected-fold]") {
    for (const int size : {kSmall, kLarge}) {
        World world(size);
        const auto work = cactus_perf::work_of([&] { world.tick(); });
        CHECK(world.registry.view<game::Slot>().size() == static_cast<std::size_t>(size));
        CHECK(world.offsets_are_sums());
        CHECK(work.candidates <= static_cast<std::uint64_t>(size));
        CHECK(work.index_visits <= static_cast<std::uint64_t>(size));
    }
}

TEST_CASE("perf: a fold over projected siblings stays within its frame time", "[perf][projected-fold][time]") {
    cactus_perf::skip_unless_timed();
    World base(kLarge);
    World twice(2 * kLarge);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kTimes);
    BENCHMARK("projected fold frame, 800 siblings") {
        base.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
