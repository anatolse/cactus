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

namespace game = cactus_gen::perf_sprite_rows;

constexpr int kSize    = 5000;
constexpr int kDrawn   = 0;
constexpr int kSprites = 1;
constexpr int kShapes  = 2;
constexpr int kLayered = 3;
constexpr int kChurned = 4;
constexpr int kRising  = 5;

// A frame of stdlib sprites, with its plain picture, may cost at most this many frames of a game
// drawing rule that draws the same picture from its own trait.
constexpr double kRatioLimit = 1.5;

// Per sprite with no effect: the drawing rule visits it once; the plain picture is computed there.
constexpr std::uint64_t kPictureRowsPerSprite = 1;

struct World {
    entt::registry registry;

    World(int size, int kind) {
        cactus_perf::load_sized(registry, [&](entt::registry& reg) {
            auto& board = reg.get<game::Board>(cactus_gen::detail::generated_named_slots().perf_sprite_rows.Field);
            board.size  = size;
            board.kind  = kind;
        });
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }
};

}  // namespace

TEST_CASE("perf: textured quads of a game drawing rule take one draw call", "[perf][drawing-rule][sprites]") {
    World world(kSize, kDrawn);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.drawing_quads == static_cast<std::uint64_t>(kSize));
    CHECK(work.drawing_draw_calls == 1);
    CHECK(work.drawing_textures == 1);
}

TEST_CASE("perf: stdlib sprites of one texture take one draw call", "[perf][drawing-rule][sprites]") {
    World world(kSize, kSprites);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.drawing_quads == static_cast<std::uint64_t>(kSize));
    CHECK(work.drawing_draw_calls == 1);
    CHECK(work.drawing_textures == 1);
}

TEST_CASE("perf: stdlib rectangles and circles take one draw call", "[perf][drawing-rule][shapes]") {
    World world(kSize, kShapes);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.drawing_quads == static_cast<std::uint64_t>(kSize));
    CHECK(work.drawing_draw_calls == 1);
}

TEST_CASE("perf: the plain picture visits each sprite once per rule", "[perf][drawing-rule][sprites]") {
    World world(kSize, kSprites);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    INFO("domain rows " << work.domain_rows);
    CHECK(work.domain_rows <= static_cast<std::uint64_t>(kSize) * kPictureRowsPerSprite);
    // No entity had a picture of its own, so the frame drops each projection in bulk.
    CHECK(work.projection_removes == 0);
}

TEST_CASE("perf: stdlib sprites with no effect store no picture", "[perf][drawing-rule][sprites][projection-fusion]") {
    World world(kSize, kSprites);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.projections == 0);
}

TEST_CASE("perf: rows already in creation order are drawn without an ordering", "[perf][drawing-rule][sprites][order]") {
    for (const int kind : {kDrawn, kSprites}) {
        INFO("kind " << kind);
        World world(kSize, kind);
        const auto work = cactus_perf::work_of([&] { world.tick(); });
        CHECK(work.orderings == 0);
        CHECK(work.key_sorts == 0);
    }
}

TEST_CASE("perf: sprites over four layers take one key sort and no ordering", "[perf][drawing-rule][sprites][order]") {
    World world(kSize, kLayered);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.key_sorts == 1);
    CHECK(work.orderings == 0);
}

TEST_CASE("perf: sprites whose layers rise with age take no key sort", "[perf][drawing-rule][sprites][order]") {
    World world(kSize, kRising);
    const auto work = cactus_perf::work_of([&] { world.tick(); });
    CHECK(work.drawing_quads == static_cast<std::uint64_t>(kSize));
    CHECK(work.key_sorts == 0);
    CHECK(work.orderings == 0);
}

TEST_CASE("perf: a middle sprite destroyed every frame takes one ordering per broken storage and frame",
          "[perf][drawing-rule][sprites][order]") {
    constexpr int kFrames = 3;
    // The destroy breaks the sprites' storage and the storage of the churn rule's own `Slot` walk.
    constexpr std::uint64_t kBrokenStorages = 2;
    World world(kSize, kChurned);
    const auto work = cactus_perf::work_of([&] {
        for (int frame = 0; frame < kFrames; ++frame) {
            world.tick();
        }
    });
    CHECK(work.drawing_quads == static_cast<std::uint64_t>(kFrames) * kSize);
    CHECK(work.orderings <= kBrokenStorages * kFrames);
}

TEST_CASE("perf: stdlib sprites draw about as fast as a game rule drawing the same picture",
          "[perf][drawing-rule][sprites][time]") {
    cactus_perf::skip_unless_timed();
    World drawn(kSize, kDrawn);
    World sprites(kSize, kSprites);
    auto drawn_step   = [&] { drawn.tick(); };
    auto sprites_step = [&] { sprites.tick(); };
    const double drawn_ms   = cactus_perf::median_ms(drawn_step);
    const double sprites_ms = cactus_perf::median_ms(sprites_step);
    INFO("game rule " << drawn_ms << " ms, stdlib sprites " << sprites_ms << " ms, ratio "
                         << sprites_ms / drawn_ms);
    CHECK(sprites_ms <= drawn_ms * kRatioLimit);
    BENCHMARK("game drawing-rule quads, 5000") {
        drawn.tick();
    };
    BENCHMARK("stdlib sprites, 5000") {
        sprites.tick();
    };
}

TEST_CASE("perf: stdlib sprites with churn every frame", "[perf][drawing-rule][sprites][time][churn]") {
    cactus_perf::skip_unless_timed();
    World churned(kSize, kChurned);
    auto step = [&] { churned.tick(); };
    INFO("churned sprites " << cactus_perf::median_ms(step) << " ms");
    CHECK(true);
    BENCHMARK("stdlib sprites, one middle destroy and one spawn per frame, 5000") {
        churned.tick();
    };
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
