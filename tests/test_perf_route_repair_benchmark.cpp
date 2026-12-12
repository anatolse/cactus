// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "perf_benchmark_support.hpp"

#include <catch2/benchmark/catch_benchmark.hpp>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <random>
#include <set>

namespace {

namespace game    = cactus_gen::perf_route_repair;
namespace backend = cactus::runtime::entt_backend;

constexpr int kSize       = 85;
constexpr int kDoubleSize = 120;  // about twice the tiles of kSize
constexpr int kFrames     = 40;

// The most entities the 8 goals' repairs take from their heaps in one frame of opening walls.
constexpr std::size_t kGrowVisitsPerFrame = 4'321;

// Limits at kSize. Work counts are exact; times are O3 measurements x 1.5.
constexpr cactus_perf::TimeLimits kGrowTimes{.base_ms = 3.1, .growth = 3.0};
constexpr cactus_perf::TimeLimits kDoorTimes{.base_ms = 5.0, .growth = 4.2};
constexpr cactus_perf::TimeLimits kBlockTimes{.base_ms = 8.2, .growth = 3.8};

enum class Scene : std::uint8_t { Grow, Doors, Block };

using Cell = std::pair<int, int>;

// A board of tiles linked to their four neighbours at cost 1, with 8 walkers
// that each read the route to their own goal on every tick.
// Grow: wall columns every 8 tiles, which open one tile per frame.
// Doors: rooms of 12 x 12 tiles, one door between neighbouring rooms; each
// frame closes or reopens one door.
// Block: a wall band across the middle with two one-tile corridors; each
// frame blocks or unblocks one corridor tile.
class Board {
public:
    Board(int size, Scene scene) : size_(size), scene_(scene) {
        const auto& slots = cactus_gen::detail::generated_named_slots().perf_route_repair;
        cactus_perf::load_sized(registry_,
                                [&](entt::registry& reg) { reg.get<game::Board>(slots.Field).size = size; });
        for (const auto tile : cactus_perf::oldest_first<game::Tile>(registry_)) {
            const auto& cell = registry_.get<game::Tile>(tile);
            tiles_.emplace(Cell{cell.x, cell.z}, tile);
        }
        for (const auto& [cell, tile] : tiles_) {
            if (open(cell)) {
                link_out(cell);
            }
        }
        place_walkers();
        plan_changes();
        tick();
        tick();
    }

    void tick() { cactus_headless_test::drive_frame(registry_); }

    // One change of the board, then a frame.
    void step() {
        change();
        tick();
    }

    [[nodiscard]] auto& routes() { return backend::derived_relation<game::Route>(registry_); }

    // Goals whose search the next change can force to compute again: a goal
    // with a chosen step on a row the change removes.
    [[nodiscard]] std::size_t goals_the_next_change_cuts() {
        const bool closes = (frame_ % 2) == 0;
        if (scene_ == Scene::Grow || !closes) {
            return 0;
        }
        const auto rows = rows_of_next_change();
        return static_cast<std::size_t>(std::ranges::count_if(goals_, [&](entt::entity goal) {
            return std::ranges::any_of(rows, [&](const auto& row) {
                const auto* entry = routes().find_entry(row.first, goal);
                return entry != nullptr && (entry->row.next == row.second || scene_ == Scene::Block);
            });
        }));
    }

    [[nodiscard]] bool walkers_follow_routes() {
        for (std::size_t index = 0; index < walkers_.size(); ++index) {
            const auto* entry = routes().find_entry(starts_[index], goals_[index]);
            if (entry == nullptr || registry_.get<game::Walker>(walkers_[index]).next != entry->row.next) {
                return false;
            }
        }
        return true;
    }

private:
    [[nodiscard]] bool wall(const Cell& cell) const {
        const auto [x, z] = cell;
        switch (scene_) {
            case Scene::Grow:
                return x % 8 == 4 && z > 0 && z < size_ - 1;
            case Scene::Doors:
                return false;
            case Scene::Block: {
                const bool band     = std::abs(z - (size_ / 2)) <= 5;
                const bool corridor = x == size_ / 3 || x == 2 * size_ / 3;
                return band && !corridor;
            }
        }
        return false;
    }

    [[nodiscard]] bool open(const Cell& cell) const {
        return tiles_.contains(cell) && (!wall(cell) || opened_.contains(cell)) && !blocked_.contains(cell);
    }

    // Doors scene: a link between rooms exists only at the door in the middle of their border.
    [[nodiscard]] bool linked(const Cell& from, const Cell& to) const {
        if (!open(from) || !open(to)) {
            return false;
        }
        if (scene_ != Scene::Doors || (from.first / 12 == to.first / 12 && from.second / 12 == to.second / 12)) {
            return true;
        }
        const bool across_x = from.first / 12 != to.first / 12;
        const auto along    = across_x ? from.second : from.first;
        return along % 12 == 6 && !closed_.contains(std::minmax(from, to));
    }

    [[nodiscard]] static std::vector<Cell> neighbours(const Cell& cell) {
        const auto [x, z] = cell;
        return {{x + 1, z}, {x - 1, z}, {x, z + 1}, {x, z - 1}};
    }

    void link_out(const Cell& cell) {
        auto& steps = backend::relation_store<game::Step>(registry_);
        for (const auto& next : neighbours(cell)) {
            if (linked(cell, next)) {
                steps.add(tiles_.at(cell), tiles_.at(next), game::Step{});
            }
        }
    }

    // Both ways between `cell` and each linked neighbour.
    void link_both(const Cell& cell) {
        auto& steps = backend::relation_store<game::Step>(registry_);
        for (const auto& next : neighbours(cell)) {
            if (linked(cell, next)) {
                steps.add(tiles_.at(cell), tiles_.at(next), game::Step{});
                steps.add(tiles_.at(next), tiles_.at(cell), game::Step{});
            }
        }
    }

    [[nodiscard]] Cell open_near(Cell cell) const {
        while (!open(cell) || (scene_ == Scene::Grow && cell.first % 8 == 4)) {
            cell.first = (cell.first + 1) % size_;
        }
        return cell;
    }

    void place_walkers() {
        const auto walkers = cactus_perf::oldest_first<game::Walker>(registry_);
        auto& located      = backend::relation_store<game::Located>(registry_);
        auto& seeks        = backend::relation_store<game::Seeks>(registry_);
        for (std::size_t index = 0; index < walkers.size(); ++index) {
            const auto i     = static_cast<int>(index);
            const auto start = open_near({((i * 61) + 11) % size_, ((i * 29) + 3) % (size_ / 3)});
            const auto goal  = open_near({((i * 37) + 5) % size_, size_ - 1 - (((i * 53) + 7) % (size_ / 3))});
            walkers_.push_back(walkers[index]);
            starts_.push_back(tiles_.at(start));
            goals_.push_back(tiles_.at(goal));
            located.add(walkers[index], starts_.back(), game::Located{});
            seeks.add(walkers[index], goals_.back(), game::Seeks{});
        }
    }

    void plan_changes() {
        std::mt19937 random(1);
        for (const auto& [cell, tile] : tiles_) {
            const auto [x, z] = cell;
            const bool grow   = scene_ == Scene::Grow && wall(cell);
            const bool block  = scene_ == Scene::Block && std::abs(z - (size_ / 2)) <= 5 && !wall(cell);
            if (grow || block) {
                cells_.push_back(cell);
            }
            const bool door_x = (x + 1) / 12 != x / 12 && z % 12 == 6 && x + 1 < size_;
            const bool door_z = (z + 1) / 12 != z / 12 && x % 12 == 6 && z + 1 < size_;
            if (scene_ == Scene::Doors && (door_x || door_z)) {
                doors_.emplace_back(cell, door_x ? Cell{x + 1, z} : Cell{x, z + 1});
            }
        }
        std::ranges::shuffle(cells_, random);
        std::ranges::shuffle(doors_, random);
    }

    [[nodiscard]] std::vector<std::pair<entt::entity, entt::entity>> rows_of_next_change() const {
        std::vector<std::pair<entt::entity, entt::entity>> rows;
        if (scene_ == Scene::Doors) {
            const auto& [a, b] = doors_[(frame_ / 2) % doors_.size()];
            rows.emplace_back(tiles_.at(a), tiles_.at(b));
            rows.emplace_back(tiles_.at(b), tiles_.at(a));
        } else {
            const auto& cell = cells_[(frame_ / 2) % cells_.size()];
            for (const auto& next : neighbours(cell)) {
                if (open(next)) {
                    rows.emplace_back(tiles_.at(cell), tiles_.at(next));
                }
            }
        }
        return rows;
    }

    void change() {
        const bool closes = (frame_ % 2) == 0;
        auto& steps       = backend::relation_store<game::Step>(registry_);
        switch (scene_) {
            case Scene::Grow: {
                const auto& cell = cells_[frame_ % cells_.size()];
                opened_.insert(cell);
                link_both(cell);
                break;
            }
            case Scene::Doors: {
                const auto& door = doors_[(frame_ / 2) % doors_.size()];
                if (closes) {
                    closed_.insert(std::minmax(door.first, door.second));
                    steps.erase(tiles_.at(door.first), tiles_.at(door.second));
                    steps.erase(tiles_.at(door.second), tiles_.at(door.first));
                } else {
                    closed_.clear();
                    steps.add(tiles_.at(door.first), tiles_.at(door.second), game::Step{});
                    steps.add(tiles_.at(door.second), tiles_.at(door.first), game::Step{});
                }
                break;
            }
            case Scene::Block: {
                const auto& cell = cells_[(frame_ / 2) % cells_.size()];
                if (closes) {
                    blocked_.insert(cell);
                    steps.erase_from(tiles_.at(cell));
                    steps.erase_to(tiles_.at(cell));
                } else {
                    blocked_.clear();
                    link_both(cell);
                }
                break;
            }
        }
        ++frame_;
    }

    entt::registry registry_;
    int size_;
    Scene scene_;
    std::map<Cell, entt::entity> tiles_;
    std::vector<entt::entity> walkers_;
    std::vector<entt::entity> starts_;
    std::vector<entt::entity> goals_;
    std::vector<Cell> cells_;
    std::vector<std::pair<Cell, Cell>> doors_;
    std::set<std::pair<Cell, Cell>> closed_;
    std::set<Cell> blocked_;
    std::set<Cell> opened_;
    std::size_t frame_ = 0;
};

// Over kFrames changes: full searches, those beyond what the changes cut, and the most repair visits of one frame.
struct Work {
    std::size_t extra_builds = 0;
    std::size_t builds       = 0;
    std::size_t repairs      = 0;
    std::size_t most_visits  = 0;
};

Work measure(Board& board) {
    Work work;
    for (int frame = 0; frame < kFrames; ++frame) {
        const auto allowed = board.goals_the_next_change_cuts();
        const auto before  = board.routes().builds();
        const auto visits  = board.routes().repair_visits();
        const auto repairs = board.routes().repairs();
        board.step();
        const auto built = board.routes().builds() - before;
        work.most_visits = std::max(work.most_visits, board.routes().repair_visits() - visits);
        work.repairs += board.routes().repairs() - repairs;
        work.builds += built;
        work.extra_builds += built > allowed ? built - allowed : 0;
        REQUIRE(board.walkers_follow_routes());
    }
    return work;
}

void time_scene(Scene scene, const cactus_perf::TimeLimits& limits) {
    cactus_perf::skip_unless_timed();
    Board base(kSize, scene);
    Board twice(kDoubleSize, scene);
    cactus_perf::require_frame_times([&] { base.step(); }, [&] { twice.step(); }, limits);
}

}  // namespace

TEST_CASE("perf: an opened wall repairs the routes without a search", "[perf][route-repair][route-grow]") {
    Board board(kSize, Scene::Grow);
    const auto work = measure(board);
    INFO("repairs " << work.repairs << ", most repair visits in a frame " << work.most_visits);
    CHECK(work.builds == 0);
    CHECK(work.repairs == kFrames * 8);
    CHECK(work.most_visits <= kGrowVisitsPerFrame);
}

TEST_CASE("perf: a toggled door searches again only for the goals it cut", "[perf][route-repair][route-doors]") {
    Board board(kSize, Scene::Doors);
    const auto work = measure(board);
    INFO("full searches over " << kFrames << " frames: " << work.builds);
    CHECK(work.extra_builds == 0);
}

TEST_CASE("perf: a blocked corridor searches again only for the goals it cut", "[perf][route-repair][route-block]") {
    Board board(kSize, Scene::Block);
    const auto work = measure(board);
    INFO("full searches over " << kFrames << " frames: " << work.builds);
    CHECK(work.extra_builds == 0);
}

TEST_CASE("perf: route repair after an opened wall stays within its frame time",
          "[perf][route-repair][route-grow][time]") {
    time_scene(Scene::Grow, kGrowTimes);
}

TEST_CASE("perf: route repair after a toggled door stays within its frame time",
          "[perf][route-repair][route-doors][time]") {
    time_scene(Scene::Doors, kDoorTimes);
}

TEST_CASE("perf: route repair after a blocked corridor stays within its frame time",
          "[perf][route-repair][route-block][time]") {
    time_scene(Scene::Block, kBlockTimes);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
