#pragma once

#include "backends/cpp-entt/binding_index.hpp"
#include "backends/cpp-entt/creation_order.hpp"
#include "backends/cpp-entt/perf_counters.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <ranges>
#include <type_traits>
#include <utility>
#include <vector>

namespace cactus::runtime::entt_backend {

// ── Storage order as creation order ──────────────────────────────────────────
// EnTT packs a storage in a dense array and removes by swap-and-pop. A storage
// that only grows by new entities keeps them oldest first, so a pass that must
// visit rows in creation order can walk it from the oldest slot (`reach()`)
// instead of sorting. The tracker of a storage follows its construct and
// destroy signals and says whether that still holds; when it does not, the
// next walk puts the whole storage back in creation order once.

template <typename Trait>
class StorageOrder {
public:
    using Storage = entt::storage_for_t<Trait>;
    static_assert(Storage::storage_policy == entt::deletion_policy::swap_and_pop,
                  "a walked storage must remove by swap-and-pop");

    explicit StorageOrder(entt::registry& registry) : registry_(&registry), epoch_(binding_index_epoch()) {
        registry.on_construct<Trait>().template connect<&StorageOrder::on_construct>(*this);
        registry.on_destroy<Trait>().template connect<&StorageOrder::on_destroy>(*this);
    }
    StorageOrder(const StorageOrder&)            = delete;
    StorageOrder(StorageOrder&&)                 = delete;
    StorageOrder& operator=(const StorageOrder&) = delete;
    StorageOrder& operator=(StorageOrder&&)      = delete;
    ~StorageOrder()                              = default;

    // Whether the storage holds its entities oldest first, as far as the signals tell.
    [[nodiscard]] bool holds() const noexcept {
        return ordered_ && epoch_ == binding_index_epoch();
    }

    // The storage, oldest first; repairs it, counting one ordering, when the order was broken.
    [[nodiscard]] Storage& ordered() {
        auto& pool = registry_->storage<Trait>();
        if (!holds()) {
            if (pool.size() > 1) {
                repair(pool);
            }
            ordered_ = true;
            epoch_   = binding_index_epoch();
        }
#ifdef CACTUS_CHECK_STORAGE_ORDER
        check(pool);
#endif
        return pool;
    }

    // After an emplace: the new row must be newer than the row before it.
    void on_construct(entt::registry& registry, entt::entity entity) {
        const auto& pool  = static_cast<const entt::sparse_set&>(registry.storage<Trait>());
        const auto  index = pool.index(entity);
        if (index == 0) {
            ordered_ = ordered_ || pool.size() == 1;
            return;
        }
        if (!ordered_) {
            return;
        }
        const auto& ordinals = registry.storage<CreationOrdinal>();
        const auto  before   = pool.data()[index - 1];
        ordered_ = ordinals.contains(entity) && ordinals.contains(before) &&
                   ordinals.get(before).value < ordinals.get(entity).value;
    }

    // Before a removal: swap-and-pop moves another row unless the removed row is the last.
    void on_destroy(entt::registry& registry, entt::entity entity) {
        const auto& pool = registry.storage<Trait>();
        ordered_         = ordered_ && pool.index(entity) + 1 == pool.size();
    }

private:
    void repair(Storage& pool) {
        const auto& ordinals = registry_->storage<CreationOrdinal>();
        rows_.clear();
        rows_.reserve(pool.size());
        for (const auto entity : static_cast<const entt::sparse_set&>(pool)) {
            rows_.emplace_back(ordinals.get(entity).value, entity);
        }
        std::ranges::sort(rows_, std::greater{});
        // sort_as puts the first entity in the newest slot.
        const auto newest_first = rows_ | std::views::values;
        pool.sort_as(newest_first.begin(), newest_first.end());
        count_ordering();
    }

#ifdef CACTUS_CHECK_STORAGE_ORDER
    void check(const Storage& pool) const {
        const auto& ordinals = registry_->storage<CreationOrdinal>();
        const auto& entities = static_cast<const entt::sparse_set&>(pool);
        for (std::size_t index = 1; index < entities.size(); ++index) {
            if (ordinals.get(entities.data()[index - 1]).value >= ordinals.get(entities.data()[index]).value) {
                std::fputs("cactus: a walked storage is out of creation order\n", stderr);
                std::abort();
            }
        }
    }
#endif

    entt::registry* registry_;
    std::uint64_t epoch_;
    bool ordered_ = false;
    std::vector<std::pair<std::uint64_t, entt::entity>> rows_;  // kept so a repair every frame reuses it
};

// The tracker of Trait's storage in `registry`, made on first use.
template <typename Trait>
[[nodiscard]] StorageOrder<Trait>& storage_order(entt::registry& registry) {
    if (auto* found = registry.ctx().find<StorageOrder<Trait>>(); found != nullptr) {
        return *found;
    }
    return registry.ctx().emplace<StorageOrder<Trait>>(registry);
}

// Trait's storage with its entities oldest first; walk it with `reach()`.
template <typename Trait>
[[nodiscard]] entt::storage_for_t<Trait>& creation_ordered_storage(entt::registry& registry) {
    return storage_order<Trait>(registry).ordered();
}

// ── Order by ─────────────────────────────────────────────────────────────────
// `compare(a, b)` is a row order as -1, 0 or 1, as cactus::num::key_order gives.

// Whether a counting sort over keys min..max is no larger than the rows it sorts.
[[nodiscard]] inline bool counting_sort_fits(std::int64_t min, std::int64_t max, std::size_t rows) noexcept {
    return max - min < static_cast<std::int64_t>(std::min<std::size_t>(rows, std::numeric_limits<std::int64_t>::max()));
}

// Orders `rows` by `compare`; rows that tie keep their order.
template <typename Row, typename Compare>
void stable_sort_rows(std::vector<Row>& rows, Compare compare) {
    std::ranges::stable_sort(rows, [&](const Row& lhs, const Row& rhs) { return compare(lhs, rhs) < 0; });
}

// Orders `rows` by one integer or boolean key, lower first or higher first when
// `descending`; rows that tie keep their order. Keys over a range larger than
// the row count fall back to a stable comparison sort.
template <typename Row, typename KeyOf>
void stable_sort_by_small_key(std::vector<Row>& rows, KeyOf key_of, bool descending) {
    if (rows.size() < 2) {
        return;
    }
    const auto key = [&](const Row& row) { return static_cast<std::int64_t>(key_of(row)); };
    auto min       = key(rows.front());
    auto max       = min;
    for (const auto& row : rows) {
        min = std::min(min, key(row));
        max = std::max(max, key(row));
    }
    if (!counting_sort_fits(min, max, rows.size())) {
        std::ranges::stable_sort(rows, [&](const Row& lhs, const Row& rhs) {
            return descending ? key(rhs) < key(lhs) : key(lhs) < key(rhs);
        });
        return;
    }
    const auto bucket = [&](const Row& row) {
        const auto offset = static_cast<std::size_t>(key(row) - min);
        return descending ? static_cast<std::size_t>(max - min) - offset : offset;
    };
    std::vector<std::size_t> starts(static_cast<std::size_t>(max - min) + 2, 0);
    for (const auto& row : rows) {
        ++starts[bucket(row) + 1];
    }
    for (std::size_t index = 1; index < starts.size(); ++index) {
        starts[index] += starts[index - 1];
    }
    std::vector<Row> sorted(rows.size());
    for (auto& row : rows) {
        sorted[starts[bucket(row)]++] = std::move(row);
    }
    rows = std::move(sorted);
}

// Orders `rows` by `compare`, whose first key `key_of` gives; rows that tie keep their order.
// An integer or boolean key takes the counting sort when its range fits.
template <typename Row, typename Compare, typename KeyOf>
void stable_sort_rows_by_key(std::vector<Row>& rows, Compare compare, KeyOf key_of, bool descending) {
    using Key = std::decay_t<std::invoke_result_t<KeyOf&, const Row&>>;
    if constexpr (std::is_same_v<Key, int> || std::is_same_v<Key, bool>) {
        stable_sort_by_small_key(rows, key_of, descending);
    } else {
        stable_sort_rows(rows, compare);
    }
}

}  // namespace cactus::runtime::entt_backend
