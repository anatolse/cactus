// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "backends/cpp-entt/runtime.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using cactus::runtime::entt_backend::connect_relation_ends;
using cactus::runtime::entt_backend::CreationOrdinal;
using cactus::runtime::entt_backend::derived_relation;
using cactus::runtime::entt_backend::Derivation;
using cactus::runtime::entt_backend::RelationStore;
using cactus::runtime::entt_backend::uncompacted_relation_store;

namespace {

struct Tile {};

struct Step {
    static constexpr bool kFromOne = false;
    static constexpr bool kToOne   = false;
    using FromTrait                = Tile;
    using ToTrait                  = Tile;
    int cost                       = 1;

    friend bool operator==(const Step&, const Step&) = default;
};

struct Reach {
    static constexpr bool kFromOne         = false;
    static constexpr bool kToOne           = false;
    static constexpr Derivation kDerivation = Derivation::Closure;
    using FromTrait                        = Tile;
    using ToTrait                          = Tile;
    using Source                           = Step;
};

struct Route {
    static constexpr Derivation kDerivation = Derivation::Shortest;
    using FromTrait                        = Tile;
    using ToTrait                          = Tile;
    using Source                           = Step;
    static std::int64_t source_cost(const Step& row) noexcept {
        return row.cost;
    }
    entt::entity next = entt::null;
    int distance      = 0;
};

struct Group {
    static constexpr Derivation kDerivation = Derivation::Components;
    using FromTrait                        = Tile;
    using ToTrait                          = Tile;
    using Source                           = Step;
};

// Over another derived relation: the closure of a closure is the closure.
struct ReachAgain {
    static constexpr Derivation kDerivation = Derivation::Closure;
    using FromTrait                        = Tile;
    using ToTrait                          = Tile;
    using Source                           = Reach;
};

// Least hops over what reaches what.
struct HopRoute {
    static constexpr Derivation kDerivation = Derivation::Shortest;
    using FromTrait                        = Tile;
    using ToTrait                          = Tile;
    using Source                           = Reach;
    static std::int64_t source_cost(const Reach& /*row*/) noexcept {
        return 1;
    }
    entt::entity next = entt::null;
    int distance      = 0;
};

using Pair = std::pair<entt::entity, entt::entity>;

struct World {
    entt::registry registry;
    std::vector<entt::entity> tiles;

    // Creation ordinals follow `order`, not entity ids, so ties are decided by ordinal.
    explicit World(std::size_t count, std::mt19937* shuffle = nullptr) {
        connect_relation_ends<Step>(registry);
        tiles.resize(count);
        registry.create(tiles.begin(), tiles.end());
        std::vector<std::uint64_t> ordinals(count);
        std::iota(ordinals.begin(), ordinals.end(), std::uint64_t{1});
        if (shuffle != nullptr) {
            std::ranges::shuffle(ordinals, *shuffle);
        }
        for (std::size_t index = 0; index < count; ++index) {
            registry.emplace<Tile>(tiles[index]);
            registry.emplace<CreationOrdinal>(tiles[index], ordinals[index]);
        }
    }

    RelationStore<Step>& steps() {
        return uncompacted_relation_store<Step>(registry);
    }

    void link(std::size_t from, std::size_t to, int cost = 1) {
        steps().add(tiles[from], tiles[to], Step{.cost = cost});
    }

    [[nodiscard]] std::uint64_t ordinal(entt::entity entity) const {
        return registry.get<CreationOrdinal>(entity).value;
    }
};

template <typename Cache>
std::vector<Pair> from_rows(Cache& cache, entt::entity from) {
    std::vector<Pair> rows;
    cache.for_each_from(from, [&](const auto& entry) { rows.emplace_back(entry.from, entry.to); });
    return rows;
}

template <typename Cache>
std::vector<Pair> to_rows(Cache& cache, entt::entity to) {
    std::vector<Pair> rows;
    cache.for_each_to(to, [&](const auto& entry) { rows.emplace_back(entry.from, entry.to); });
    return rows;
}

// ── Brute-force references ──────────────────────────────────────────────────

constexpr std::int64_t kUnreached = std::numeric_limits<std::int64_t>::max();

struct Reference {
    std::vector<std::vector<std::int64_t>> cost;  // least cost of one or more rows
    std::vector<std::vector<std::int64_t>> walk;  // least cost of zero or more rows

    [[nodiscard]] bool reaches(std::size_t a, std::size_t b) const {
        return walk[a][b] != kUnreached;
    }
};

Reference reference(World& world) {
    const auto n = world.tiles.size();
    Reference ref{.cost = std::vector(n, std::vector<std::int64_t>(n, kUnreached)),
                  .walk = std::vector(n, std::vector<std::int64_t>(n, kUnreached))};
    std::map<entt::entity, std::size_t> index;
    for (std::size_t i = 0; i < n; ++i) {
        index[world.tiles[i]] = i;
        ref.walk[i][i]        = 0;
    }
    world.steps().for_each_live([&](const auto& entry) {
        const auto a   = index.at(entry.from);
        const auto b   = index.at(entry.to);
        ref.cost[a][b] = std::min(ref.cost[a][b], std::int64_t{std::max(entry.row.cost, 0)});
        ref.walk[a][b] = std::min(ref.walk[a][b], ref.cost[a][b]);
    });
    for (std::size_t k = 0; k < n; ++k) {
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t j = 0; j < n; ++j) {
                if (ref.walk[i][k] != kUnreached && ref.walk[k][j] != kUnreached) {
                    ref.walk[i][j] = std::min(ref.walk[i][j], ref.walk[i][k] + ref.walk[k][j]);
                }
            }
        }
    }
    // One or more rows: a first row, then any walk.
    for (std::size_t i = 0; i < n; ++i) {
        world.steps().for_each_from(world.tiles[i], [&](const auto& entry) {
            const auto w     = index.at(entry.to);
            const auto first = std::int64_t{std::max(entry.row.cost, 0)};
            for (std::size_t j = 0; j < n; ++j) {
                if (ref.walk[w][j] != kUnreached) {
                    ref.cost[i][j] = std::min(ref.cost[i][j], first + ref.walk[w][j]);
                }
            }
        });
    }
    return ref;
}

// The lowest-ordinal second entity of a least-cost chain from `a` to `b`.
entt::entity reference_next(World& world, const Reference& ref, std::size_t a, std::size_t b) {
    std::map<entt::entity, std::size_t> index;
    for (std::size_t i = 0; i < world.tiles.size(); ++i) {
        index[world.tiles[i]] = i;
    }
    entt::entity best = entt::null;
    world.steps().for_each_from(world.tiles[a], [&](const auto& entry) {
        const auto w = index.at(entry.to);
        if (ref.walk[w][b] == kUnreached || std::max(entry.row.cost, 0) + ref.walk[w][b] != ref.cost[a][b]) {
            return;
        }
        if (best == entt::null || world.ordinal(entry.to) < world.ordinal(best)) {
            best = entry.to;
        }
    });
    return best;
}

// Runtime caches compare what they keep with a full computation, as in a check build.
struct CheckBuild {
    CheckBuild() { cactus::runtime::entt_backend::incremental_check_built() = true; }
    ~CheckBuild() { cactus::runtime::entt_backend::incremental_check_built() = false; }
    CheckBuild(const CheckBuild&)            = delete;
    CheckBuild& operator=(const CheckBuild&) = delete;
    CheckBuild(CheckBuild&&)                 = delete;
    CheckBuild& operator=(CheckBuild&&)      = delete;
};

void random_links(World& world, std::mt19937& random, int edges) {
    std::uniform_int_distribution<std::size_t> pick(0, world.tiles.size() - 1);
    std::uniform_int_distribution<int> cost(-2, 4);
    for (int edge = 0; edge < edges; ++edge) {
        world.link(pick(random), pick(random), cost(random));
    }
    world.steps().compact();
}

}  // namespace

// ── Revisions ───────────────────────────────────────────────────────────────

TEST_CASE("RelationStore: the revision changes only with rows or fields", "[runtime][relations][derived]") {
    World world(3);
    auto& store      = world.steps();
    auto revision    = store.revision();
    const auto moved = [&] {
        const auto now     = store.revision();
        const bool changed = now != revision;
        revision           = now;
        return changed;
    };
    world.link(0, 1, 2);
    CHECK(moved());
    world.link(0, 1, 2);
    CHECK_FALSE(moved());
    world.link(0, 1, 3);
    CHECK(moved());
    store.compact();
    CHECK_FALSE(moved());
    store.begin_run();
    store.keep(world.tiles[0], world.tiles[1], Step{.cost = 3});
    store.drop_unstamped();
    CHECK_FALSE(moved());
    store.begin_run();
    store.drop_unstamped();
    CHECK(moved());
    store.compact();
    CHECK_FALSE(moved());
    world.link(1, 2);
    CHECK(moved());
    world.registry.destroy(world.tiles[2]);
    CHECK(moved());
}

TEST_CASE("RelationStore: two stores never share a revision", "[runtime][relations][derived]") {
    RelationStore<Step> first;
    RelationStore<Step> second;
    CHECK(first.revision() != second.revision());
}

// ── Closure ─────────────────────────────────────────────────────────────────

TEST_CASE("Derived closure: forward and reverse match the brute force", "[runtime][relations][derived]") {
    std::mt19937 random(7);
    for (int round = 0; round < 25; ++round) {
        World world(9, &random);
        random_links(world, random, 12);
        const auto ref = reference(world);
        auto& reach    = derived_relation<Reach>(world.registry);
        const auto n   = world.tiles.size();
        for (std::size_t a = 0; a < n; ++a) {
            std::vector<Pair> forward;
            std::vector<Pair> reverse;
            for (std::size_t b = 0; b < n; ++b) {
                CHECK(reach.contains(world.tiles[a], world.tiles[b]) == ref.reaches(a, b));
                CHECK(reach.contains_by_from(world.tiles[a], world.tiles[b]) == ref.reaches(a, b));
                CHECK(reach.contains_by_to(world.tiles[a], world.tiles[b]) == ref.reaches(a, b));
                if (ref.reaches(a, b)) {
                    forward.emplace_back(world.tiles[a], world.tiles[b]);
                }
                if (ref.reaches(b, a)) {
                    reverse.emplace_back(world.tiles[b], world.tiles[a]);
                }
            }
            const auto by_ordinal = [&](bool from_end) {
                return [&, from_end](const Pair& left, const Pair& right) {
                    return from_end ? world.ordinal(left.first) < world.ordinal(right.first)
                                    : world.ordinal(left.second) < world.ordinal(right.second);
                };
            };
            std::ranges::sort(forward, by_ordinal(false));
            std::ranges::sort(reverse, by_ordinal(true));
            CHECK(from_rows(reach, world.tiles[a]) == forward);
            CHECK(to_rows(reach, world.tiles[a]) == reverse);
            CHECK(reach.has_from(world.tiles[a]) == !forward.empty());
            CHECK(reach.has_to(world.tiles[a]) == !reverse.empty());
        }
    }
}

TEST_CASE("Derived closure: a chain holds every step and each entity with itself", "[runtime][relations][derived]") {
    World world(3);
    world.link(0, 1);
    world.link(1, 2);
    auto& reach      = derived_relation<Reach>(world.registry);
    const auto& tile = world.tiles;
    CHECK(from_rows(reach, tile[0]) == std::vector<Pair>{{tile[0], tile[0]}, {tile[0], tile[1]}, {tile[0], tile[2]}});
    CHECK(from_rows(reach, tile[1]) == std::vector<Pair>{{tile[1], tile[1]}, {tile[1], tile[2]}});
    CHECK(to_rows(reach, tile[2]) == std::vector<Pair>{{tile[0], tile[2]}, {tile[1], tile[2]}, {tile[2], tile[2]}});
    CHECK_FALSE(reach.contains(tile[2], tile[0]));
}

TEST_CASE("Derived closure: an end-trait carrier reaches itself without rows", "[runtime][relations][derived]") {
    World world(2);
    auto& reach = derived_relation<Reach>(world.registry);
    CHECK(reach.contains(world.tiles[0], world.tiles[0]));
    CHECK(reach.contains_by_from(world.tiles[0], world.tiles[0]));
    CHECK(reach.has_from(world.tiles[0]));
    CHECK(reach.has_to(world.tiles[0]));
    REQUIRE(reach.find_entry(world.tiles[0], world.tiles[0], true) != nullptr);
    CHECK_FALSE(reach.contains(world.tiles[0], world.tiles[1]));
}

TEST_CASE("Derived closure: an entity without the end trait reaches nothing", "[runtime][relations][derived]") {
    World world(1);
    const auto bare = world.registry.create();
    world.registry.emplace<CreationOrdinal>(bare, std::uint64_t{10});
    CHECK_FALSE(derived_relation<Reach>(world.registry).contains(bare, bare));
    CHECK_FALSE(derived_relation<Reach>(world.registry).has_from(bare));
    world.registry.emplace<Tile>(bare);
    CHECK(derived_relation<Reach>(world.registry).contains(bare, bare));
    world.registry.remove<Tile>(bare);
    CHECK_FALSE(derived_relation<Reach>(world.registry).contains(bare, bare));
    CHECK(derived_relation<Reach>(world.registry).contains(world.tiles[0], world.tiles[0]));
}

TEST_CASE("Derived closure: a cycle test is a step and a chain back", "[runtime][relations][derived]") {
    World world(3);
    world.link(0, 1);
    world.link(1, 0);
    world.link(1, 2);
    const auto on_cycle = [&](std::size_t a) {
        bool found = false;
        world.steps().for_each_from(world.tiles[a], [&](const auto& entry) {
            found = found || derived_relation<Reach>(world.registry).contains(entry.to, world.tiles[a]);
        });
        return found;
    };
    CHECK(on_cycle(0));
    CHECK(on_cycle(1));
    CHECK_FALSE(on_cycle(2));
}

TEST_CASE("Derived closure: an unchanged source rebuilds nothing", "[runtime][relations][derived]") {
    World world(4);
    world.link(0, 1);
    world.link(1, 2);
    auto& reach = derived_relation<Reach>(world.registry);
    CHECK(reach.contains(world.tiles[0], world.tiles[2]));
    const auto builds = reach.builds();
    CHECK(derived_relation<Reach>(world.registry).contains(world.tiles[1], world.tiles[2]));
    CHECK(derived_relation<Reach>(world.registry).contains(world.tiles[0], world.tiles[2]));
    CHECK(reach.builds() == builds);
    world.link(2, 3);
    CHECK(derived_relation<Reach>(world.registry).contains(world.tiles[0], world.tiles[3]));
    CHECK(reach.builds() == builds + 1);
}

TEST_CASE("Derived closure: links that disappear drop their rows", "[runtime][relations][derived]") {
    World world(3);
    world.link(0, 1);
    world.link(1, 2);
    CHECK(derived_relation<Reach>(world.registry).contains(world.tiles[0], world.tiles[2]));
    world.steps().erase(world.tiles[1], world.tiles[2]);
    world.steps().compact();
    CHECK_FALSE(derived_relation<Reach>(world.registry).contains(world.tiles[0], world.tiles[2]));
    world.registry.destroy(world.tiles[1]);
    CHECK(from_rows(derived_relation<Reach>(world.registry), world.tiles[0]) ==
          std::vector<Pair>{{world.tiles[0], world.tiles[0]}});
}

TEST_CASE("Derived closure: over a derived source", "[runtime][relations][derived]") {
    std::mt19937 random(11);
    World world(8, &random);
    random_links(world, random, 10);
    auto& once  = derived_relation<Reach>(world.registry);
    auto& twice = derived_relation<ReachAgain>(world.registry);
    for (const auto a : world.tiles) {
        for (const auto b : world.tiles) {
            CHECK(twice.contains(a, b) == once.contains(a, b));
        }
    }
}

// ── Shortest ────────────────────────────────────────────────────────────────

TEST_CASE("Derived shortest: forward and reverse give the brute-force rows", "[runtime][relations][derived]") {
    std::mt19937 random(3);
    for (int round = 0; round < 25; ++round) {
        World world(9, &random);
        random_links(world, random, 16);
        const auto ref = reference(world);
        auto& route    = derived_relation<Route>(world.registry);
        const auto n   = world.tiles.size();
        using Row      = std::tuple<entt::entity, entt::entity, entt::entity, int>;
        std::set<Row> forward;
        std::set<Row> reverse;
        std::set<Row> expected;
        for (std::size_t a = 0; a < n; ++a) {
            route.for_each_from(world.tiles[a], [&](const auto& entry) {
                forward.emplace(entry.from, entry.to, entry.row.next, entry.row.distance);
            });
            route.for_each_to(world.tiles[a], [&](const auto& entry) {
                reverse.emplace(entry.from, entry.to, entry.row.next, entry.row.distance);
            });
            for (std::size_t b = 0; b < n; ++b) {
                const bool reached = a != b && ref.cost[a][b] != kUnreached;
                CHECK(route.contains_by_from(world.tiles[a], world.tiles[b]) == reached);
                CHECK(route.contains_by_to(world.tiles[a], world.tiles[b]) == reached);
                const auto* by_from = route.find_entry(world.tiles[a], world.tiles[b], true);
                const auto* by_to   = route.find_entry(world.tiles[a], world.tiles[b], false);
                CHECK((by_from != nullptr) == reached);
                CHECK((by_to != nullptr) == reached);
                if (!reached) {
                    continue;
                }
                CHECK(by_from->row.next == by_to->row.next);
                CHECK(by_from->row.distance == by_to->row.distance);
                expected.emplace(world.tiles[a],
                                 world.tiles[b],
                                 reference_next(world, ref, a, b),
                                 static_cast<int>(ref.cost[a][b]));
            }
        }
        CHECK(forward == expected);
        CHECK(reverse == expected);
    }
}

TEST_CASE("Derived shortest: the cheapest step, and ties by creation order", "[runtime][relations][derived]") {
    // a=0, b=1, c=2, d=3; b is older than c.
    World world(4);
    world.link(0, 1, 1);
    world.link(1, 3, 1);
    world.link(0, 2, 1);
    world.link(2, 3, 5);
    // Each read goes through the accessor, which drops rows a source change made stale.
    const auto row = [&](std::size_t from, std::size_t to) {
        std::optional<std::pair<entt::entity, int>> found;
        derived_relation<Route>(world.registry).for_each_to(world.tiles[to], [&](const auto& entry) {
            if (entry.from == world.tiles[from]) {
                found.emplace(entry.row.next, entry.row.distance);
            }
        });
        return found;
    };
    CHECK(row(0, 3) == std::pair{world.tiles[1], 2});
    world.link(2, 3, 1);
    CHECK(row(0, 3) == std::pair{world.tiles[1], 2});
    world.link(1, 3, 2);
    CHECK(row(0, 3) == std::pair{world.tiles[2], 2});
    CHECK_FALSE(row(3, 0).has_value());
    CHECK_FALSE(derived_relation<Route>(world.registry).contains(world.tiles[0], world.tiles[0]));
}

TEST_CASE("Derived shortest: negative costs count as zero", "[runtime][relations][derived]") {
    World world(3);
    world.link(0, 1, -5);
    world.link(1, 2, 3);
    std::optional<int> distance;
    derived_relation<Route>(world.registry).for_each_from(world.tiles[0], [&](const auto& entry) {
        if (entry.to == world.tiles[2]) {
            distance = entry.row.distance;
        }
    });
    CHECK(distance == 3);
}

TEST_CASE("Derived shortest: a chain over the int range is dropped", "[runtime][relations][derived]") {
    constexpr int kMax = std::numeric_limits<int>::max();
    World world(3);
    world.link(0, 1, kMax);
    world.link(1, 2, 1);
    auto& route = derived_relation<Route>(world.registry);
    CHECK(route.contains(world.tiles[0], world.tiles[1]));
    CHECK(route.contains(world.tiles[1], world.tiles[2]));
    CHECK_FALSE(route.contains(world.tiles[0], world.tiles[2]));
    CHECK(from_rows(route, world.tiles[0]) == std::vector<Pair>{{world.tiles[0], world.tiles[1]}});
}

// ── Shortest repair ─────────────────────────────────────────────────────────

namespace {

using RouteRow = std::tuple<entt::entity, entt::entity, entt::entity, int>;

template <typename Cache>
std::vector<RouteRow> route_rows(Cache& cache, entt::entity key, bool forward) {
    std::vector<RouteRow> rows;
    const auto add = [&](const auto& entry) {
        rows.emplace_back(entry.from, entry.to, entry.row.next, entry.row.distance);
    };
    if (forward) {
        cache.for_each_from(key, add);
    } else {
        cache.for_each_to(key, add);
    }
    return rows;
}

// The rows a cache that never saw an earlier world gives for `key`.
std::vector<RouteRow> fresh_rows(World& world, entt::entity key, bool forward) {
    cactus::runtime::entt_backend::RouteCache<Route> fresh;
    fresh.refresh(world.registry);
    return route_rows(fresh, key, forward);
}

std::string describe(const std::vector<RouteRow>& rows) {
    std::string text;
    for (const auto& [from, to, next, distance] : rows) {
        text += std::to_string(entt::to_integral(from)) + ">" + std::to_string(entt::to_integral(to)) + " n" +
                std::to_string(entt::to_integral(next)) + " d" + std::to_string(distance) + "  ";
    }
    return text;
}

std::vector<RouteRow> kept_rows(World& world, entt::entity key, bool forward) {
    return route_rows(derived_relation<Route>(world.registry), key, forward);
}

// A 4 x 4 grid of tiles, each linked both ways to its right and lower neighbour at cost 1.
World grid_world() {
    World world(16);
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t col = 0; col < 4; ++col) {
            const auto at = (row * 4) + col;
            if (col + 1 < 4) {
                world.link(at, at + 1);
                world.link(at + 1, at);
            }
            if (row + 1 < 4) {
                world.link(at, at + 4);
                world.link(at + 4, at);
            }
        }
    }
    world.steps().compact();
    return world;
}

}  // namespace

TEST_CASE("Derived shortest: an added row repairs cached keys without a search", "[runtime][relations][derived]") {
    auto world        = grid_world();
    const auto& tiles = world.tiles;
    auto& route       = derived_relation<Route>(world.registry);
    (void)kept_rows(world, tiles[15], false);
    (void)kept_rows(world, tiles[0], true);
    const auto builds = route.builds();
    world.link(0, 15, 1);
    world.link(5, 10, 0);
    CHECK(kept_rows(world, tiles[15], false) == fresh_rows(world, tiles[15], false));
    CHECK(kept_rows(world, tiles[0], true) == fresh_rows(world, tiles[0], true));
    CHECK(route.builds() == builds);
    CHECK(route.find_entry(tiles[0], tiles[15]) != nullptr);
    CHECK(route.find_entry(tiles[0], tiles[15])->row.distance == 1);
}

TEST_CASE("Derived shortest: a new row that ties with an older step takes it as next", "[runtime][relations][derived]") {
    auto world        = grid_world();
    const auto& tiles = world.tiles;
    auto& route       = derived_relation<Route>(world.registry);
    (void)kept_rows(world, tiles[15], false);
    REQUIRE(route.find_entry(tiles[5], tiles[15]) != nullptr);
    REQUIRE(route.find_entry(tiles[5], tiles[15])->row.next == tiles[6]);
    const auto builds = route.builds();
    // Tile 2 is 4 steps from tile 15 like tile 6, and older.
    world.link(5, 2, 0);
    CHECK(kept_rows(world, tiles[15], false) == fresh_rows(world, tiles[15], false));
    CHECK(route.find_entry(tiles[5], tiles[15])->row.next == tiles[2]);
    CHECK(route.find_entry(tiles[5], tiles[15])->row.distance == 4);
    CHECK(route.builds() == builds);
}

TEST_CASE("Derived shortest: a new row into a tile that reaches no goal visits nothing", "[runtime][relations][derived]") {
    auto world        = grid_world();
    const auto& tiles = world.tiles;
    auto& route       = derived_relation<Route>(world.registry);
    const auto before = kept_rows(world, tiles[15], false);
    const auto lone   = world.registry.create();
    world.registry.emplace<Tile>(lone);
    world.registry.emplace<CreationOrdinal>(lone, std::uint64_t{17});
    const auto builds = route.builds();
    const auto repairs = route.repairs();
    const auto visits  = route.repair_visits();
    world.steps().add(tiles[15], lone, Step{.cost = 1});
    CHECK(kept_rows(world, tiles[15], false) == before);
    CHECK(route.builds() == builds);
    CHECK(route.repairs() == repairs + 1);
    CHECK(route.repair_visits() == visits);
}

TEST_CASE("Derived shortest: a removed row no chosen chain used changes nothing", "[runtime][relations][derived]") {
    auto world        = grid_world();
    const auto& tiles = world.tiles;
    auto& route       = derived_relation<Route>(world.registry);
    const auto before = kept_rows(world, tiles[0], false);
    const auto builds = route.builds();
    // Toward tile 0 nothing steps away from it: 0 -> 1 is no tile's chosen step.
    world.steps().erase(tiles[0], tiles[1]);
    world.steps().compact();
    CHECK(kept_rows(world, tiles[0], false) == before);
    CHECK(before == fresh_rows(world, tiles[0], false));
    CHECK(route.builds() == builds);
}

TEST_CASE("Derived shortest: a removed chosen step recomputes only its key", "[runtime][relations][derived]") {
    auto world        = grid_world();
    const auto& tiles = world.tiles;
    auto& route       = derived_relation<Route>(world.registry);
    (void)kept_rows(world, tiles[3], false);
    (void)kept_rows(world, tiles[12], false);
    const auto builds = route.builds();
    // 2 -> 3 is the step tile 2 takes toward tile 3; toward tile 12 it is never taken.
    world.steps().erase(tiles[2], tiles[3]);
    world.steps().compact();
    CHECK(kept_rows(world, tiles[3], false) == fresh_rows(world, tiles[3], false));
    CHECK(kept_rows(world, tiles[12], false) == fresh_rows(world, tiles[12], false));
    CHECK(route.builds() == builds + 1);
}

TEST_CASE("Derived shortest: a key no pass read since the last change is dropped", "[runtime][relations][derived]") {
    auto world        = grid_world();
    const auto& tiles = world.tiles;
    (void)kept_rows(world, tiles[3], false);
    (void)kept_rows(world, tiles[12], false);
    world.link(0, 5, 1);
    CHECK(derived_relation<Route>(world.registry).cached_keys() == 2);
    (void)kept_rows(world, tiles[3], false);
    world.link(1, 6, 1);
    CHECK(derived_relation<Route>(world.registry).cached_keys() == 1);
    CHECK(kept_rows(world, tiles[3], false) == fresh_rows(world, tiles[3], false));
}

TEST_CASE("Derived shortest: a derived source searches every kept key again", "[runtime][relations][derived]") {
    World world(4);
    const auto& tiles = world.tiles;
    world.link(0, 1);
    world.link(1, 2);
    auto& hops = derived_relation<HopRoute>(world.registry);
    REQUIRE(hops.find_entry(tiles[0], tiles[2]) != nullptr);
    const auto builds = hops.builds();
    world.link(2, 3);
    const auto* entry = derived_relation<HopRoute>(world.registry).find_entry(tiles[0], tiles[3]);
    REQUIRE(entry != nullptr);
    CHECK(entry->row.distance == 1);
    CHECK(hops.find_entry(tiles[0], tiles[2]) != nullptr);
    CHECK(hops.builds() == builds + 2);
    CHECK(hops.repairs() == 0);
}

TEST_CASE("Derived shortest: a restored world searches every key again", "[runtime][relations][derived]") {
    auto world        = grid_world();
    const auto& tiles = world.tiles;
    auto& route       = derived_relation<Route>(world.registry);
    (void)kept_rows(world, tiles[15], false);
    const auto builds = route.builds();
    cactus::runtime::entt_backend::reset_world(world.registry);
    CHECK(derived_relation<Route>(world.registry).cached_keys() == 0);
    CHECK(kept_rows(world, tiles[15], false) == fresh_rows(world, tiles[15], false));
    CHECK(route.builds() == builds + 1);
}

TEST_CASE("Derived shortest: the check build names a wrong repair", "[runtime][relations][derived][incremental-check]") {
    using Catch::Matchers::ContainsSubstring;
    using cactus::runtime::entt_backend::keep_row_name;
    const CheckBuild check;
    auto world        = grid_world();
    const auto& tiles = world.tiles;
    (void)kept_rows(world, tiles[15], false);
    auto* kept = derived_relation<Route>(world.registry).kept_key(tiles[15], false);
    REQUIRE(kept != nullptr);
    // Tile 14 claims to be at the goal, so a new row into it repairs tile 0 to a wrong distance.
    kept->labels[entt::to_entity(tiles[14])].distance = 0;
    world.link(0, 14, 1);
    const auto row = "reverse key " + keep_row_name(tiles[15]) + " differs from a full search at row " +
                     keep_row_name(tiles[0]) + " -> " + keep_row_name(tiles[15]);
    CHECK_THROWS_WITH(derived_relation<Route>(world.registry), ContainsSubstring("Route") && ContainsSubstring(row));
}

TEST_CASE("Derived shortest: repaired keys equal fresh searches under random changes",
          "[runtime][relations][derived][fuzz]") {
    constexpr int kBatches = 2'400;
    const CheckBuild check;
    std::uint64_t next_ordinal = 1'000;
    for (const unsigned seed : {1U, 2U, 3U, 4U}) {
        std::mt19937 random(seed);
        std::uniform_int_distribution<std::size_t> size(2, 40);
        World world(size(random), &random);
        const auto pick = [&] {
            return std::uniform_int_distribution<std::size_t>(0, world.tiles.size() - 1)(random);
        };
        std::uniform_int_distribution<int> cost(-2, 5);
        std::uniform_int_distribution<int> percent(0, 99);
        const auto edges = static_cast<int>(world.tiles.size() * 2);
        for (int edge = 0; edge < edges; ++edge) {
            world.link(pick(), pick(), cost(random));
        }
        world.steps().compact();
        for (int batch = 0; batch < kBatches / 4; ++batch) {
            const auto changes = 1 + (percent(random) % 4);
            for (int change = 0; change < changes; ++change) {
                const auto roll = percent(random);
                const auto from = world.tiles[pick()];
                const auto to   = world.tiles[pick()];
                if (roll < 40) {
                    world.steps().add(from, to, Step{.cost = cost(random)});
                } else if (roll < 75) {
                    std::vector<Pair> gone;
                    world.steps().for_each_from(from, [&](const auto& entry) {
                        if (percent(random) < 50) {
                            gone.emplace_back(entry.from, entry.to);
                        }
                    });
                    for (const auto& [a, b] : gone) {
                        world.steps().erase(a, b);
                    }
                } else if (roll < 97) {
                    world.steps().for_each_to(to, [&](const auto& entry) {
                        world.steps().add(entry.from, entry.to, Step{.cost = cost(random)});
                    });
                } else {
                    // A tile goes; its index comes back as a younger tile.
                    const auto index = pick();
                    world.registry.destroy(world.tiles[index]);
                    const auto made = world.registry.create();
                    world.registry.emplace<Tile>(made);
                    world.registry.emplace<CreationOrdinal>(made, next_ordinal++);
                    world.tiles[index] = made;
                }
            }
            world.steps().compact();
            // Most reads come back to a few keys, so most compared keys were repaired.
            const auto keys = 1 + (percent(random) % 5);
            for (int read = 0; read < keys; ++read) {
                const auto index   = percent(random) < 80 ? pick() % 6 : pick();
                const auto key     = world.tiles[index % world.tiles.size()];
                const bool forward = percent(random) < 50;
                const auto kept  = kept_rows(world, key, forward);
                const auto fresh = fresh_rows(world, key, forward);
                INFO("seed " << seed << ", batch " << batch << ", forward " << forward << ", key "
                              << entt::to_integral(key) << "\nkept:  " << describe(kept) << "\nfresh: " << describe(fresh));
                REQUIRE(kept == fresh);
            }
        }
    }
}

// ── Components ──────────────────────────────────────────────────────────────

TEST_CASE("Derived components: every member maps to its group's oldest", "[runtime][relations][derived]") {
    std::mt19937 random(5);
    for (int round = 0; round < 25; ++round) {
        World world(10, &random);
        random_links(world, random, 7);
        auto& group  = derived_relation<Group>(world.registry);
        const auto n = world.tiles.size();
        for (std::size_t m = 0; m < n; ++m) {
            auto root = world.tiles[m];
            std::vector<bool> seen(n, false);
            std::vector<std::size_t> frontier{m};
            seen[m] = true;
            while (!frontier.empty()) {
                const auto at = frontier.back();
                frontier.pop_back();
                for (std::size_t next = 0; next < n; ++next) {
                    const bool edge = world.steps().contains(world.tiles[at], world.tiles[next]) ||
                                      world.steps().contains(world.tiles[next], world.tiles[at]);
                    if (edge && !seen[next]) {
                        seen[next] = true;
                        frontier.push_back(next);
                    }
                }
            }
            for (std::size_t other = 0; other < n; ++other) {
                if (seen[other] && world.ordinal(world.tiles[other]) < world.ordinal(root)) {
                    root = world.tiles[other];
                }
            }
            CHECK(from_rows(group, world.tiles[m]) == std::vector<Pair>{{world.tiles[m], root}});
            CHECK(group.contains(world.tiles[m], root));
            CHECK(group.has_to(root));
        }
    }
}

TEST_CASE("Derived components: merge, split and lone members", "[runtime][relations][derived]") {
    World world(6);
    const auto& t = world.tiles;
    world.link(0, 1);
    world.link(3, 4);
    auto root_of = [&](std::size_t member) {
        std::vector<Pair> rows = from_rows(derived_relation<Group>(world.registry), t[member]);
        REQUIRE(rows.size() == 1);
        return rows.front().second;
    };
    CHECK(root_of(1) == t[0]);
    CHECK(root_of(4) == t[3]);
    CHECK(root_of(5) == t[5]);
    world.link(4, 1);
    CHECK(root_of(4) == t[0]);
    CHECK(root_of(3) == t[0]);
    CHECK(to_rows(derived_relation<Group>(world.registry), t[0]) ==
          std::vector<Pair>{{t[0], t[0]}, {t[1], t[0]}, {t[3], t[0]}, {t[4], t[0]}});
    world.registry.destroy(t[1]);
    CHECK(root_of(0) == t[0]);
    CHECK(root_of(4) == t[3]);
    const auto late = world.registry.create();
    world.registry.emplace<Tile>(late);
    world.registry.emplace<CreationOrdinal>(late, 100U);
    CHECK(from_rows(derived_relation<Group>(world.registry), late) == std::vector<Pair>{{late, late}});
    world.registry.remove<Tile>(late);
    CHECK(from_rows(derived_relation<Group>(world.registry), late).empty());
    auto& group = derived_relation<Group>(world.registry);
    std::vector<Pair> all;
    for (const auto& entry : group.rows()) {
        all.emplace_back(entry.from, entry.to);
    }
    CHECK(all == std::vector<Pair>{{t[0], t[0]}, {t[2], t[2]}, {t[3], t[3]}, {t[4], t[3]}, {t[5], t[5]}});
}

TEST_CASE("Derived rows: exact entries share a goal and survive cache growth", "[runtime][relations][row-join]") {
    World world(32);
    for (std::size_t index = 0; index + 1 < world.tiles.size(); ++index) {
        world.link(index, index + 1);
    }
    auto& routes      = derived_relation<Route>(world.registry);
    const auto* first = routes.find_entry(world.tiles[0], world.tiles[31]);
    REQUIRE(first != nullptr);
    CHECK(first->row.distance == 31);
    for (std::size_t index = 0; index < 20; ++index) {
        const auto* entry = routes.find_entry(world.tiles[index], world.tiles[31]);
        REQUIRE(entry != nullptr);
        CHECK(entry->from == world.tiles[index]);
        CHECK(entry->row.distance == static_cast<int>(31 - index));
    }
    CHECK(routes.cached_keys() == 1);
    CHECK(routes.builds() == 1);
    for (std::size_t index = 1; index < 31; ++index) {
        REQUIRE(routes.find_entry(world.tiles[0], world.tiles[index]) != nullptr);
    }
    CHECK(first->row.distance == 31);
    CHECK(first->row.next == world.tiles[1]);
    CHECK(routes.find_entry(world.tiles[31], world.tiles[0]) == nullptr);
    CHECK(routes.find_entry(world.tiles[0], world.tiles[0]) == nullptr);
    CHECK(routes.find_entry(world.tiles[0], static_cast<entt::entity>(entt::null)) == nullptr);
    const auto* forward = routes.find_entry(world.tiles[1], world.tiles[31], true);
    REQUIRE(forward != nullptr);
    CHECK(forward->row.distance == 30);
    world.link(0, 31, 1);
    const auto* changed = derived_relation<Route>(world.registry).find_entry(world.tiles[0], world.tiles[31]);
    REQUIRE(changed != nullptr);
    CHECK(changed->row.distance == 1);
    CHECK(changed->row.next == world.tiles[31]);
    const auto* reach = derived_relation<Reach>(world.registry).find_entry(world.tiles[0], world.tiles[31]);
    REQUIRE(reach != nullptr);
    CHECK(reach->from == world.tiles[0]);
}

TEST_CASE("Derived rows: exact component entries keep isolated members", "[runtime][relations][row-join]") {
    World world(3);
    world.link(0, 1);
    auto& groups = derived_relation<Group>(world.registry);
    REQUIRE(groups.find_entry(world.tiles[1], world.tiles[0]) != nullptr);
    REQUIRE(groups.find_entry(world.tiles[2], world.tiles[2]) != nullptr);
    CHECK(groups.find_entry(world.tiles[1], world.tiles[1]) == nullptr);
    CHECK(groups.find_entry(static_cast<entt::entity>(entt::null), world.tiles[0]) == nullptr);
}

TEST_CASE("Derived relations: the check build catches a cache that missed a change",
          "[runtime][relations][derived][incremental-check]") {
    using cactus::runtime::entt_backend::change_feeds;
    using cactus::runtime::entt_backend::IncrementalCheckFailure;
    const CheckBuild check;
    World world(4);
    world.link(0, 1);
    auto& reach  = derived_relation<Reach>(world.registry);
    auto& groups = derived_relation<Group>(world.registry);
    CHECK(from_rows(reach, world.tiles[0]).size() == 2);
    CHECK(groups.rows().size() == 4);
    world.link(1, 2);
    CHECK_NOTHROW(derived_relation<Reach>(world.registry));
    CHECK(from_rows(reach, world.tiles[0]).size() == 3);
    CHECK_NOTHROW(derived_relation<Group>(world.registry));
    CHECK(groups.rows().size() == 4);

    // A row no feed saw: each cache's reader loses what it learned.
    world.link(2, 3);
    auto& feeds = change_feeds(world.registry);
    (void)feeds.take(feeds.reader_of(&reach));
    (void)feeds.take(feeds.reader_of(&groups));
    CHECK_THROWS_AS(derived_relation<Reach>(world.registry), IncrementalCheckFailure);
    CHECK_THROWS_AS(derived_relation<Group>(world.registry), IncrementalCheckFailure);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
