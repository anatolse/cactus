// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#define CACTUS_CHECK_STORAGE_ORDER
#include "backends/cpp-entt/row_order.hpp"

#include "common/numeric.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <random>
#include <vector>

using namespace cactus::runtime::entt_backend;

namespace {

struct Walked {
    int value = 0;
};
struct Other {};

entt::entity make_ordered(entt::registry& registry) {
    const auto entity = registry.create();
    registry.emplace<CreationOrdinal>(entity, CreationOrdinal{.value = generated_next_creation_ordinal()});
    return entity;
}

entt::entity make_walked(entt::registry& registry) {
    const auto entity = make_ordered(registry);
    registry.emplace<Walked>(entity);
    return entity;
}

std::vector<entt::entity> packed(entt::registry& registry) {
    const auto& pool = static_cast<const entt::sparse_set&>(registry.storage<Walked>());
    return {pool.data(), pool.data() + pool.size()};
}

std::vector<entt::entity> walked(entt::registry& registry) {
    std::vector<entt::entity> rows;
    for (auto&& [entity, value] : creation_ordered_storage<Walked>(registry).reach()) {
        rows.push_back(entity);
    }
    return rows;
}

struct Row {
    int key   = 0;
    int index = 0;

    bool operator==(const Row&) const = default;
};

std::vector<Row> random_rows(std::mt19937& random, std::size_t count, int min, int max) {
    std::vector<Row> rows(count);
    for (std::size_t index = 0; index < count; ++index) {
        rows[index] = Row{.key = std::uniform_int_distribution<int>(min, max)(random), .index = static_cast<int>(index)};
    }
    return rows;
}

std::vector<Row> stable_by_key(std::vector<Row> rows, bool descending) {
    std::ranges::stable_sort(rows, [&](const Row& lhs, const Row& rhs) {
        return cactus::num::key_order(lhs.key, rhs.key, descending) < 0;
    });
    return rows;
}

}  // namespace

TEST_CASE("EnTT storage: reach() walks the oldest slot first and swap-and-pop moves the last row",
          "[row-order][entt]") {
    entt::registry registry;
    const auto a = make_walked(registry);
    const auto b = make_walked(registry);
    const auto c = make_walked(registry);
    std::vector<entt::entity> reached;
    for (auto&& [entity, value] : registry.storage<Walked>().reach()) {
        reached.push_back(entity);
    }
    CHECK(reached == std::vector{a, b, c});
    std::vector<entt::entity> begun(registry.storage<Walked>().entt::sparse_set::begin(),
                                    registry.storage<Walked>().entt::sparse_set::end());
    CHECK(begun == std::vector{c, b, a});
    registry.erase<Walked>(a);
    CHECK(packed(registry) == std::vector{c, b});
}

TEST_CASE("storage order: appends of new entities and a last-slot destroy keep the order", "[row-order]") {
    entt::registry registry;
    const auto a = make_walked(registry);
    (void)walked(registry);
    const auto b = make_walked(registry);
    const auto c = make_walked(registry);
    CHECK(storage_order<Walked>(registry).holds());
    registry.destroy(c);
    CHECK(storage_order<Walked>(registry).holds());
    CHECK(walked(registry) == std::vector{a, b});
}

TEST_CASE("storage order: a middle destroy breaks the order and one walk repairs it", "[row-order]") {
    entt::registry registry;
    const auto a = make_walked(registry);
    const auto b = make_walked(registry);
    const auto c = make_walked(registry);
    const auto d = make_walked(registry);
    (void)walked(registry);
    registry.destroy(b);
    CHECK_FALSE(storage_order<Walked>(registry).holds());
    CHECK(packed(registry) == std::vector{a, d, c});
    CHECK(walked(registry) == std::vector{a, c, d});
    CHECK(storage_order<Walked>(registry).holds());
    CHECK(packed(registry) == std::vector{a, c, d});
}

TEST_CASE("storage order: a trait added to an older entity breaks the order", "[row-order]") {
    entt::registry registry;
    const auto older = make_ordered(registry);
    const auto b     = make_walked(registry);
    const auto c     = make_walked(registry);
    (void)walked(registry);
    registry.emplace<Walked>(older);
    CHECK_FALSE(storage_order<Walked>(registry).holds());
    CHECK(walked(registry) == std::vector{older, b, c});
}

TEST_CASE("storage order: an entity with no creation ordinal breaks the order", "[row-order]") {
    entt::registry registry;
    (void)make_walked(registry);
    (void)walked(registry);
    const auto bare = registry.create();
    registry.emplace<Walked>(bare);
    CHECK_FALSE(storage_order<Walked>(registry).holds());
}

TEST_CASE("storage order: a new world breaks the order", "[row-order]") {
    entt::registry registry;
    (void)make_walked(registry);
    (void)make_walked(registry);
    (void)walked(registry);
    CHECK(storage_order<Walked>(registry).holds());
    announce_world_changed(registry);
    CHECK_FALSE(storage_order<Walked>(registry).holds());
    (void)walked(registry);
    CHECK(storage_order<Walked>(registry).holds());
}

TEST_CASE("storage order: a cleared storage holds again from its first row", "[row-order]") {
    entt::registry registry;
    (void)make_walked(registry);
    (void)make_walked(registry);
    (void)walked(registry);
    registry.clear<Walked>();
    CHECK_FALSE(storage_order<Walked>(registry).holds());
    const auto first = make_walked(registry);
    CHECK(storage_order<Walked>(registry).holds());
    const auto second = make_walked(registry);
    CHECK(storage_order<Walked>(registry).holds());
    CHECK(walked(registry) == std::vector{first, second});
}

TEST_CASE("storage order: the walk equals a sort by creation ordinal after random changes", "[row-order]") {
    for (const unsigned seed : {1U, 7U, 42U, 1234U}) {
        INFO("seed " << seed);
        entt::registry registry;
        std::mt19937 random(seed);
        std::vector<entt::entity> alive;
        for (int step = 0; step < 400; ++step) {
            const auto pick = [&] { return alive[std::uniform_int_distribution<std::size_t>(0, alive.size() - 1)(random)]; };
            switch (std::uniform_int_distribution<int>(0, 5)(random)) {
                case 0:
                case 1:
                    alive.push_back(make_walked(registry));
                    break;
                case 2:
                    alive.push_back(make_ordered(registry));
                    break;
                case 3:
                    if (!alive.empty()) {
                        const auto doomed = pick();
                        registry.destroy(doomed);
                        std::erase(alive, doomed);
                    }
                    break;
                case 4:
                    if (!alive.empty()) {
                        const auto entity = pick();
                        if (registry.all_of<Walked>(entity)) {
                            registry.erase<Walked>(entity);
                        } else {
                            registry.emplace<Walked>(entity);
                        }
                    }
                    break;
                default:
                    if (!alive.empty()) {
                        const auto entity = pick();
                        if (!registry.all_of<Other>(entity)) {
                            registry.emplace<Other>(entity);
                        }
                    }
                    break;
            }
            if (step % 9 != 0) {
                continue;
            }
            std::vector<entt::entity> rows;
            for (auto&& [entity, value] : creation_ordered_storage<Walked>(registry).reach()) {
                if (registry.all_of<Other>(entity)) {
                    rows.push_back(entity);
                }
            }
            CHECK(rows == creation_ordered(registry, registry.view<Walked, Other>()));
            CHECK(storage_order<Walked>(registry).holds());
        }
    }
}

TEST_CASE("order by: a counting sort fits when the key range is no larger than the rows", "[row-order][order-by]") {
    CHECK(counting_sort_fits(0, 3, 4));
    CHECK_FALSE(counting_sort_fits(0, 4, 4));
    CHECK(counting_sort_fits(-2, -2, 1));
    CHECK_FALSE(counting_sort_fits(0, 1000000, 2));
}

TEST_CASE("order by: the small-key sort equals a stable sort by key", "[row-order][order-by]") {
    std::mt19937 random(5);
    for (const bool descending : {false, true}) {
        for (const auto& [count, min, max] : {std::tuple{100, 0, 3}, std::tuple{100, -50, 48}, std::tuple{100, -50, 49},
                                             std::tuple{100, 0, 100}, std::tuple{2, 0, 1000000}, std::tuple{1, 5, 5}}) {
            INFO("descending " << descending << " count " << count << " keys " << min << ".." << max);
            auto rows           = random_rows(random, static_cast<std::size_t>(count), min, max);
            const auto expected = stable_by_key(rows, descending);
            stable_sort_by_small_key(rows, [](const Row& row) { return row.key; }, descending);
            CHECK(rows == expected);
        }
    }
}

TEST_CASE("order by: boolean keys sort false first, or true first when descending", "[row-order][order-by]") {
    std::mt19937 random(9);
    for (const bool descending : {false, true}) {
        auto rows           = random_rows(random, 50, 0, 1);
        const auto expected = stable_by_key(rows, descending);
        stable_sort_by_small_key(rows, [](const Row& row) { return row.key != 0; }, descending);
        CHECK(rows == expected);
    }
}

TEST_CASE("order by: the general stable sort keeps ties in their order", "[row-order][order-by]") {
    std::mt19937 random(11);
    auto rows           = random_rows(random, 200, 0, 9);
    const auto expected = stable_by_key(rows, true);
    stable_sort_rows(rows, [](const Row& lhs, const Row& rhs) { return cactus::num::key_order(lhs.key, rhs.key, true); });
    CHECK(rows == expected);
}

TEST_CASE("order by: a one-key sort equals a stable sort by key for integer and other keys", "[row-order][order-by]") {
    std::mt19937 random(13);
    const auto compare = [](const Row& lhs, const Row& rhs) { return cactus::num::key_order(lhs.key, rhs.key, false); };
    auto by_int         = random_rows(random, 100, 0, 9);
    const auto expected = stable_by_key(by_int, false);
    auto by_float       = by_int;
    stable_sort_rows_by_key(by_int, compare, [](const Row& row) { return row.key; }, false);
    stable_sort_rows_by_key(by_float, compare, [](const Row& row) { return static_cast<float>(row.key); }, false);
    CHECK(by_int == expected);
    CHECK(by_float == expected);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
