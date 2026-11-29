// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

#include <catch2/benchmark/catch_benchmark.hpp>

namespace {

namespace game = cactus_gen::perf_projected_read;

constexpr int kSide   = 100;
constexpr int kDirect = 0;
constexpr int kCopied = 1;

// A frame that projects and reads back a copy may cost at most this many frames that read the source.
constexpr double kRatioLimit = 1.5;

struct World {
    entt::registry registry;

    World(int side, int kind) {
        cactus_perf::load_sized(registry, [&](entt::registry& reg) {
            auto& board = reg.get<game::Board>(cactus_gen::detail::generated_named_slots().perf_projected_read.Field);
            board.size  = side;
            board.kind  = kind;
        });
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }
};

}  // namespace

TEST_CASE("perf: a plain copy read back stores no projection", "[perf][projection-fusion]") {
    World world(kSide, kCopied);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.projections == 0);
    const auto& out = world.registry.get<game::Out>(cactus_perf::oldest_first<game::Out>(world.registry).back());
    const auto last = static_cast<float>((kSide * kSide) - 1);
    CHECK(out.sum == last + ((last * 2.0F) + 1.0F) + 1.0F);
}

TEST_CASE("perf: reading a plain copy costs about as much as reading its source",
          "[perf][projection-fusion][time]") {
    cactus_perf::skip_unless_timed();
    World direct(kSide, kDirect);
    World copied(kSide, kCopied);
    auto direct_step = [&] { direct.tick(); };
    auto copied_step = [&] { copied.tick(); };
    const double direct_ms = cactus_perf::median_ms(direct_step);
    const double copied_ms = cactus_perf::median_ms(copied_step);
    INFO("direct " << direct_ms << " ms, copied " << copied_ms << " ms, ratio " << copied_ms / direct_ms);
    CHECK(copied_ms <= direct_ms * kRatioLimit);
    BENCHMARK("read the source, 10000") {
        direct.tick();
    };
    BENCHMARK("read a plain copy, 10000") {
        copied.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
