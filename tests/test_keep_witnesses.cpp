// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "backends/cpp-entt/keep_versions.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <map>
#include <set>
#include <utility>
#include <vector>

using namespace cactus::runtime::entt_backend;

namespace {

struct Tile {};

struct LinkRow {
    static constexpr bool kFromOne = false;
    static constexpr bool kToOne   = false;
    using FromTrait                = Tile;
    using ToTrait                  = Tile;
};

struct CostRow {
    static constexpr bool kFromOne = false;
    static constexpr bool kToOne   = false;
    using FromTrait                = Tile;
    using ToTrait                  = Tile;
    int cost                       = 0;

};

using Entry     = RelationStore<LinkRow>::Entry;
using Tuple     = KeepWitnesses::Tuple;
using Rows      = std::vector<std::pair<entt::entity, entt::entity>>;
using Neighbors = std::multimap<entt::entity, entt::entity>;

KeepElement entity_element(entt::entity entity) {
    return {.from = entity};
}

Tuple tuple_of(entt::entity first, entt::entity second) {
    return {.first = KeepWitnesses::key(entity_element(first)), .second = KeepWitnesses::key(entity_element(second))};
}

// A keep of `Kept(a, b)` for every pair of tiles that `links` joins, with positions by entity value.
struct LinkedKeep {
    Neighbors links;
    std::set<entt::entity> live;
    KeepWitnesses witnesses;

    void full_run() {
        witnesses.clear();
        for (const auto& [from, to] : links) {
            witnesses.add(tuple_of(from, to), KeepWitnesses::key(from, to));
        }
    }

    std::optional<KeepRowChanges<Entry>> delta(std::array<std::vector<KeepElement>, 2> seeds, std::vector<Entry>& kept) {
        const auto partners = [&](std::size_t side, const KeepElement& element, const auto& visit) {
            for (const auto& [from, to] : links) {
                if (side == 0 && from == element.from) {
                    visit(entity_element(to));
                }
                if (side == 1 && to == element.from) {
                    visit(entity_element(from));
                }
            }
        };
        const auto position = [&](std::size_t, const KeepElement& element) -> std::optional<std::uint64_t> {
            if (!live.contains(element.from)) {
                return std::nullopt;
            }
            return static_cast<std::uint64_t>(entt::to_integral(element.from));
        };
        const auto evaluate = [&](const KeepElement& first, const KeepElement& second) {
            const auto [begin, end] = links.equal_range(first.from);
            if (std::any_of(begin, end, [&](const auto& link) { return link.second == second.from; })) {
                kept.push_back({.from = first.from, .to = second.from, .row = {}});
            }
        };
        return keep_tuple_delta(witnesses, std::move(seeds), 1000, partners, position, evaluate, kept);
    }
};

Rows ends_of(const std::vector<Entry>& rows) {
    Rows ends;
    for (const auto& row : rows) {
        ends.emplace_back(row.from, row.to);
    }
    return ends;
}

}  // namespace

TEST_CASE("keep witnesses: two tuples produce one row, and the row leaves with the last one", "[keep-witnesses]") {
    const auto a    = entt::entity{1};
    const auto b    = entt::entity{2};
    const auto c    = entt::entity{3};
    const auto row  = KeepWitnesses::key(a, c);
    KeepWitnesses witnesses;
    witnesses.add(tuple_of(a, b), row);
    witnesses.add(tuple_of(a, c), row);
    CHECK(witnesses.witnessed(row));
    witnesses.move(tuple_of(a, b), std::nullopt);
    CHECK(witnesses.witnessed(row));
    CHECK(witnesses.take_touched() == std::vector<std::pair<KeepWitnesses::Key, bool>>{{row, true}});
    witnesses.move(tuple_of(a, c), std::nullopt);
    CHECK_FALSE(witnesses.witnessed(row));
    CHECK(witnesses.take_touched() == std::vector<std::pair<KeepWitnesses::Key, bool>>{{row, true}});
}

TEST_CASE("keep witnesses: a tuple a full run produces twice counts once", "[keep-witnesses]") {
    const auto a   = entt::entity{1};
    const auto b   = entt::entity{2};
    const auto row = KeepWitnesses::key(a, b);
    KeepWitnesses witnesses;
    witnesses.add(tuple_of(a, b), row);
    witnesses.add(tuple_of(a, b), row);
    witnesses.move(tuple_of(a, b), std::nullopt);
    CHECK_FALSE(witnesses.witnessed(row));
}

TEST_CASE("keep witnesses: an element's old tuples are found after its neighbourhood changed", "[keep-witnesses]") {
    const auto a = entt::entity{1};
    const auto b = entt::entity{2};
    const auto c = entt::entity{3};
    LinkedKeep keep{.links = {{a, b}, {a, c}}, .live = {a, b, c}};
    keep.full_run();
    std::vector<KeepElement> visited;
    keep.witnesses.for_each_tuple_of(0, KeepWitnesses::key(entity_element(a)), [&](const Tuple& tuple) {
        visited.push_back(KeepWitnesses::element(tuple.second));
    });
    CHECK(visited.size() == 2);

    // The link a → b is gone: a's current partners no longer reach b, its witness index does.
    keep.links.erase(keep.links.find(a));
    std::vector<Entry> kept;
    const auto changes = keep.delta({std::vector{entity_element(a)}, std::vector<KeepElement>{}}, kept);
    REQUIRE(changes.has_value());
    CHECK(changes->removed == Rows{{a, b}});
    CHECK(changes->added.empty());
    CHECK(keep.witnesses.witnessed(KeepWitnesses::key(a, c)));
    std::size_t old_tuples = 0;
    keep.witnesses.for_each_tuple_of(1, KeepWitnesses::key(entity_element(b)), [&](const Tuple&) { ++old_tuples; });
    CHECK(old_tuples == 0);
}

TEST_CASE("keep witnesses: added rows take the position of their first producing tuple", "[keep-witnesses]") {
    const auto a = entt::entity{1};
    const auto b = entt::entity{2};
    const auto c = entt::entity{3};
    const auto d = entt::entity{4};
    LinkedKeep keep{.links = {}, .live = {a, b, c, d}};
    keep.full_run();
    keep.links = {{c, d}, {a, d}, {b, a}};
    std::vector<Entry> kept;
    // Seeds arrive in no order; the run walks tuples by the first element, then the second.
    const auto changes =
        keep.delta({std::vector{entity_element(c)}, std::vector{entity_element(d), entity_element(a)}}, kept);
    REQUIRE(changes.has_value());
    CHECK(ends_of(changes->added) == Rows{{a, d}, {b, a}, {c, d}});
    CHECK(changes->removed.empty());
}

TEST_CASE("keep witnesses: a tuple whose element left its binding drops its row", "[keep-witnesses]") {
    const auto a = entt::entity{1};
    const auto b = entt::entity{2};
    LinkedKeep keep{.links = {{a, b}}, .live = {a, b}};
    keep.full_run();
    keep.live.erase(b);
    std::vector<Entry> kept;
    const auto changes = keep.delta({std::vector<KeepElement>{}, std::vector{entity_element(b)}}, kept);
    REQUIRE(changes.has_value());
    CHECK(changes->removed == Rows{{a, b}});
    CHECK(kept.empty());
}

TEST_CASE("keep witnesses: a seed outside its binding reaches only its old tuples", "[keep-witnesses]") {
    KeepWitnesses witnesses;
    std::vector<Entry> kept;
    std::size_t visited = 0;
    const auto changes  = keep_tuple_delta(
        witnesses,
        {std::vector{KeepElement{.from = entt::entity{1}}}, std::vector<KeepElement>{}},
        10,
        [&](std::size_t, const KeepElement&, const auto& visit) {
            ++visited;
            visit(KeepElement{.from = entt::entity{2}});
        },
        [](std::size_t side, const KeepElement&) {
            return side == 0 ? std::nullopt : std::optional<std::uint64_t>{0};
        },
        [&](const KeepElement&, const KeepElement&) {},
        kept);
    REQUIRE(changes.has_value());
    CHECK(visited == 0);
}

TEST_CASE("keep witnesses: a run over its limit evaluates nothing", "[keep-witnesses]") {
    KeepWitnesses witnesses;
    std::vector<Entry> kept;
    bool evaluated     = false;
    const auto changes = keep_tuple_delta(
        witnesses,
        {std::vector{KeepElement{.from = entt::entity{1}}}, std::vector<KeepElement>{}},
        1,
        [](std::size_t, const KeepElement&, const auto& visit) {
            visit(KeepElement{.from = entt::entity{2}});
            visit(KeepElement{.from = entt::entity{3}});
        },
        [](std::size_t, const KeepElement&) { return std::optional<std::uint64_t>{0}; },
        [&](const KeepElement&, const KeepElement&) { evaluated = true; },
        kept);
    CHECK_FALSE(changes.has_value());
    CHECK_FALSE(evaluated);
}

TEST_CASE("keep witnesses: a row still kept takes the new values of its tuples", "[keep-witnesses]") {
    using CostEntry = RelationStore<CostRow>::Entry;
    const auto a    = entt::entity{1};
    const auto b    = entt::entity{2};
    KeepWitnesses witnesses;
    witnesses.add(tuple_of(a, b), KeepWitnesses::key(a, b));
    std::vector<CostEntry> kept;
    const auto changes = keep_tuple_delta(
        witnesses,
        {std::vector{entity_element(a)}, std::vector<KeepElement>{}},
        10,
        [&](std::size_t, const KeepElement&, const auto& visit) { visit(entity_element(b)); },
        [](std::size_t, const KeepElement&) { return std::optional<std::uint64_t>{0}; },
        [&](const KeepElement&, const KeepElement&) { kept.push_back({.from = a, .to = b, .row = {.cost = 7}}); },
        kept);
    REQUIRE(changes.has_value());
    CHECK(changes->added.empty());
    REQUIRE(changes->updated.size() == 1);
    CHECK(changes->updated.front().row.cost == 7);
}

TEST_CASE("keep witnesses: keep_row_delta re-evaluates changed source rows oldest first", "[keep-witnesses]") {
    entt::registry registry;
    std::vector<entt::entity> e(4);
    registry.create(e.begin(), e.end());
    RelationStore<LinkRow> sources;
    sources.add(e[0], e[1], {});
    sources.add(e[1], e[2], {});
    sources.add(e[2], e[3], {});
    KeepWitnesses witnesses;
    // Every source row keeps its reverse; the full run saw only the first one.
    witnesses.add({.first = KeepWitnesses::key(e[0], e[1])}, KeepWitnesses::key(e[1], e[0]));
    std::vector<Entry> kept;
    const auto passes  = [](const Entry&) { return true; };
    const auto body    = [&](const Entry& source) { kept.push_back({.from = source.to, .to = source.from, .row = {}}); };
    const auto changes = keep_row_delta(sources, witnesses, Rows{{e[2], e[3]}, {e[1], e[2]}, {e[3], e[0]}}, passes,
                                        body, kept);
    CHECK(ends_of(changes.added) == Rows{{e[2], e[1]}, {e[3], e[2]}});
    CHECK(changes.removed.empty());
    sources.erase(e[0], e[1]);
    kept.clear();
    const auto gone = keep_row_delta(sources, witnesses, Rows{{e[0], e[1]}}, passes, body, kept);
    CHECK(gone.removed == Rows{{e[1], e[0]}});
    CHECK(gone.added.empty());
}

TEST_CASE("relation store: counts the rows at each end", "[keep-witnesses]") {
    entt::registry registry;
    std::vector<entt::entity> e(3);
    registry.create(e.begin(), e.end());
    RelationStore<LinkRow> store;
    store.add(e[0], e[1], {});
    store.add(e[0], e[2], {});
    store.add(e[1], e[2], {});
    CHECK(store.count_from(e[0]) == 2);
    CHECK(store.count_to(e[2]) == 2);
    store.erase(e[0], e[2]);
    CHECK(store.count_from(e[0]) == 1);
    CHECK(store.count_to(e[2]) == 1);
    store.compact();
    CHECK(store.count_from(e[0]) == 1);
    CHECK(store.count_to(e[2]) == 1);
    CHECK(store.count_from(e[2]) == 0);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
