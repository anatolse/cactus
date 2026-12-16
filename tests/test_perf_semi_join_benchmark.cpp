// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

#include <catch2/benchmark/catch_benchmark.hpp>

#include <map>

namespace {

namespace game    = cactus_gen::perf_semi_join;
namespace backend = cactus::runtime::entt_backend;

constexpr int kSize       = 85;
constexpr int kDoubleSize = 120;  // about twice the tiles of kSize

// Limits at kSize. Work counts are exact; times are O3 measurements x 1.5.
constexpr std::uint64_t kCandidatesPerFrame = 0;
constexpr std::uint64_t kCommandsPerFrame   = 0;
constexpr cactus_perf::TimeLimits kTimes{.base_ms = 0.05, .growth = 3.0};

// Tiles walk to their four edge neighbors. Units stand on spread tiles; only
// the oldest unit can work, on the tile in the far corner.
struct World {
    entt::registry registry;
    entt::entity worker = entt::null;
    entt::entity target = entt::null;

    explicit World(int size) {
        const auto& slots = cactus_gen::detail::generated_named_slots().perf_semi_join;
        cactus_perf::load_sized(registry, [&](entt::registry& reg) { reg.get<game::Board>(slots.Field).size = size; });
        std::map<std::pair<int, int>, entt::entity> at;
        const auto tiles = cactus_perf::oldest_first<game::Tile>(registry);
        for (const auto tile : tiles) {
            const auto& cell = registry.get<game::Tile>(tile);
            at.emplace(std::pair{cell.x, cell.z}, tile);
        }
        auto& step = backend::relation_store<game::Step>(registry);
        for (const auto& [position, tile] : at) {
            const auto [x, z] = position;
            for (const auto& [dx, dz] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
                const auto next = at.find({x + dx, z + dz});
                if (next != at.end()) {
                    step.add(tile, next->second, game::Step{});
                }
            }
        }
        const auto units = cactus_perf::oldest_first<game::Unit>(registry);
        auto& located    = backend::relation_store<game::Located>(registry);
        for (std::size_t i = 0; i < units.size(); ++i) {
            located.add(units[i], tiles[(i * 113) % tiles.size()], game::Located{});
        }
        worker = units.front();
        target = at.at({size - 1, size - 1});
        backend::relation_store<game::CanWork>(registry).add(worker, target, game::CanWork{});
        tick();
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    [[nodiscard]] bool claimed() {
        auto& claims = backend::relation_store<game::Claim>(registry);
        return claims.size() == 1 && claims.contains(worker, target);
    }
};

}  // namespace

TEST_CASE("perf: units with no work row skip the routes from their tile", "[perf][semi-join]") {
    World world(kSize);
    REQUIRE(world.claimed());
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(world.claimed());
    CHECK(work.candidates <= kCandidatesPerFrame);
    CHECK(work.commands <= kCommandsPerFrame);
}

TEST_CASE("perf: a semi-joined row pass stays within its frame time", "[perf][semi-join][time]") {
    cactus_perf::skip_unless_timed();
    World base(kSize);
    World twice(kDoubleSize);
    cactus_perf::require_frame_times([&] { base.tick(); }, [&] { twice.tick(); }, kTimes);
    BENCHMARK("semi join frame, 85x85") {
        base.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
