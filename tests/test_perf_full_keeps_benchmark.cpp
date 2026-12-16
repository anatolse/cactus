// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace game    = cactus_gen::perf_full_keeps;
namespace backend = cactus::runtime::entt_backend;

constexpr int kSize       = 2000;
constexpr int kDoubleSize = 4000;

// The ledger of keeps that still run over their whole selection: the candidates each
// checks after one change of an entity it reads, at N and at 2N tiles. A change that
// lets one of them run by changes updates its line, which then shows bounded work.
struct LedgerLine {
    std::string_view rule;
    std::string_view reason;
    std::uint64_t at_base    = 0;
    std::uint64_t at_doubled = 0;
};

constexpr LedgerLine kSeen{.rule       = "perf_full_keeps.SeenTiles",
                           .reason     = "a grid plan",
                           .at_base    = 278,
                           .at_doubled = 558};
constexpr LedgerLine kNear{.rule       = "perf_full_keeps.NearTiles",
                           .reason     = "a dense-index plan with `or` branches",
                           .at_base    = 3997,
                           .at_doubled = 7997};
constexpr LedgerLine kBehind{.rule       = "perf_full_keeps.BehindPosts",
                             .reason     = "a nested-loop plan",
                             .at_base    = 1600,
                             .at_doubled = 6400};
constexpr LedgerLine kLow{.rule       = "perf_full_keeps.LowTiles",
                          .reason     = "a named entity read",
                          .at_base    = 2000,
                          .at_doubled = 4000};

struct World {
    entt::registry registry;

    explicit World(int size) {
        const auto& slots = cactus_gen::detail::generated_named_slots().perf_full_keeps;
        cactus_perf::load_sized(registry, [&](entt::registry& reg) { reg.get<game::Board>(slots.Field).size = size; });
        tick();
        tick();
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
    }

    // The candidates `rule` checked in the frame after `change`.
    template <typename Change>
    [[nodiscard]] std::uint64_t work_after(std::string_view rule, Change&& change) {
        std::forward<Change>(change)(registry);
        backend::keep_work().clear();
        tick();
        const auto found = backend::keep_work().find(rule);
        return found == backend::keep_work().end() ? 0 : found->second.candidates;
    }
};

template <typename Change>
void check_ledger(const LedgerLine& line, const Change& change) {
    World base(kSize);
    World doubled(kDoubleSize);
    const auto at_base    = base.work_after(line.rule, change);
    const auto at_doubled = doubled.work_after(line.rule, change);
    INFO(line.rule << " (" << line.reason << ") checked " << at_base << " candidates at N and " << at_doubled
                   << " at 2N");
    CHECK(at_base == line.at_base);
    CHECK(at_doubled == line.at_doubled);
}

template <typename Trait>
[[nodiscard]] entt::entity first_of(entt::registry& registry) {
    return cactus_perf::oldest_first<Trait>(registry).front();
}

}  // namespace

TEST_CASE("perf ledger: a keep with a grid plan re-checks every scout's region", "[perf][full-keeps]") {
    check_ledger(kSeen, [](entt::registry& registry) {
        registry.patch<game::Scout>(first_of<game::Scout>(registry), [](game::Scout& scout) { scout.x += 1.0F; });
    });
}

TEST_CASE("perf ledger: a keep with a dense-index plan and branches re-checks every tile", "[perf][full-keeps]") {
    check_ledger(kNear, [](entt::registry& registry) { registry.remove<game::Open>(first_of<game::Open>(registry)); });
}

TEST_CASE("perf ledger: a keep with a nested-loop plan re-checks every pair", "[perf][full-keeps]") {
    check_ledger(kBehind, [](entt::registry& registry) {
        registry.patch<game::Post>(first_of<game::Post>(registry), [](game::Post& post) { post.x += 1; });
    });
}

TEST_CASE("perf ledger: a keep that reads a named entity re-checks every row", "[perf][full-keeps]") {
    check_ledger(kLow, [](entt::registry& registry) {
        registry.patch<game::Tile>(first_of<game::Tile>(registry), [](game::Tile& tile) { tile.shade -= 1; });
    });
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
