#pragma once

#include "backends/cpp-entt/creation_order.hpp"
#include "backends/cpp-entt/relation_store.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <numeric>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cactus::runtime::entt_backend {

enum class Derivation : std::uint8_t { Closure, Shortest, Components };

template <typename Row>
concept DerivedRow = requires {
    Row::kDerivation;
    typename Row::Source;
};

template <typename Row>
struct DerivedEntry {
    entt::entity from;
    entt::entity to;
    Row row;
};

template <typename Row>
class ClosureCache;
template <typename Row>
class RouteCache;
template <typename Row>
class ComponentCache;

template <typename Row>
using DerivedRelation = std::conditional_t<
    Row::kDerivation == Derivation::Closure,
    ClosureCache<Row>,
    std::conditional_t<Row::kDerivation == Derivation::Shortest, RouteCache<Row>, ComponentCache<Row>>>;

template <DerivedRow Row>
DerivedRelation<Row>& derived_relation(entt::registry& registry);

template <DerivedRow Row>
const RelationStore<Row>& materialized_relation(entt::registry& registry);

// The live rows of `Row`'s relation as a store: its own when stored, materialized when derived.
template <typename Row>
const RelationStore<Row>& source_rows(entt::registry& registry) {
    if constexpr (DerivedRow<Row>) {
        return materialized_relation<Row>(registry);
    } else {
        return relation_store<Row>(registry);
    }
}

namespace derived_detail {

constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

using store_detail::at;
using store_detail::slot;

// The creation ordinal of an entry's end that is not the key.
inline auto other_end_ordinal(const entt::registry& registry, bool key_is_from) {
    return [&registry, key_is_from](const auto& entry) {
        return creation_ordinal(registry, key_is_from ? entry.to : entry.from);
    };
}

// Entries oldest-first by the end that is not the key.
template <typename Entry>
void sort_by_other_end(const entt::registry& registry, std::vector<Entry>& rows, bool key_is_from) {
    std::ranges::sort(rows, {}, other_end_ordinal(registry, key_is_from));
}

inline constexpr auto ends = [](const auto& entry) { return std::pair{entry.from, entry.to}; };

}  // namespace derived_detail

// Revision bookkeeping shared by every derived cache: a cache reads the feeds
// of its source's rows and, for closure and components, of its end trait, and
// is current while neither changed.
template <typename Row>
class DerivedCacheBase {
public:
    // A fresh value whenever the cache drops its rows.
    [[nodiscard]] std::uint64_t revision() const noexcept {
        return revision_;
    }

    // How many times rows were computed: one per cached key, or per whole rebuild.
    [[nodiscard]] std::size_t builds() const noexcept {
        return builds_;
    }

    [[nodiscard]] std::pair<std::uint64_t, std::uint64_t> order_of(const DerivedEntry<Row>& entry) const {
        return {creation_ordinal(*registry_, entry.from), creation_ordinal(*registry_, entry.to)};
    }

protected:
    // Only a `shortest` cache over a stored source learns which rows changed; the others learn "all".
    static constexpr bool kReadsRows = Row::kDerivation == Derivation::Shortest && !DerivedRow<typename Row::Source>;

    // The source changes since the last call; empty while the cached rows are current.
    FeedChanges sync(entt::registry& registry) {
        // Concurrent readers reach here; an unchanged value must not be written.
        if (registry_ != &registry) {
            registry_ = &registry;
        }
        auto& feeds = change_feeds(registry);
        if (world_ != feeds.world()) {
            reader_ = feeds.reader_of(this);
            follow(registry, feeds, reader_);
            world_ = feeds.world();
        }
        auto changes = feeds.take(reader_);
        // A derived source has no feed: its rows change with its cache's revision.
        if constexpr (DerivedRow<typename Row::Source>) {
            if (const auto current = source_rows<typename Row::Source>(registry).revision();
                current != source_revision_) {
                source_revision_ = current;
                changes.all      = true;
            }
        }
        if (changes.empty()) {
            return changes;
        }
        revision_ = next_relation_revision();
        if constexpr (kReadsRows) {
            feeds.limit(reader_, source().size());
        }
        return changes;
    }

    [[nodiscard]] const RelationStore<typename Row::Source>& source() const {
        return source_rows<typename Row::Source>(*registry_);
    }

    void count_build() noexcept {
        ++builds_;
    }

    [[nodiscard]] entt::registry& registry() const noexcept {
        return *registry_;
    }

private:
    // Closure and components also change when an end-trait carrier comes or goes.
    void follow(entt::registry& registry, ChangeFeeds& feeds, std::uint32_t reader) {
        if constexpr (kReadsRows) {
            feeds.read(follow_relation<typename Row::Source>(registry, feeds), reader, FeedEnd::Row);
        } else if constexpr (!DerivedRow<typename Row::Source>) {
            feeds.read_whole(follow_relation<typename Row::Source>(registry, feeds), reader);
        }
        if constexpr (Row::kDerivation != Derivation::Shortest) {
            feeds.read_whole(follow_trait<typename Row::FromTrait>(registry, feeds), reader);
        }
    }

    entt::registry* registry_      = nullptr;
    std::uint64_t world_           = 0;
    std::uint32_t reader_          = 0;
    std::uint64_t source_revision_ = 0;
    std::uint64_t revision_        = 0;
    std::size_t builds_            = 0;
};

// Rows of one key: oldest-first by the other end, plus a bitset of the other ends.
template <typename Row>
struct KeyedRows {
    std::vector<DerivedEntry<Row>> rows;
    std::vector<std::uint64_t> bits;

    [[nodiscard]] bool has(entt::entity entity) const noexcept {
        const auto index = static_cast<std::size_t>(entt::to_entity(entity));
        return index / 64 < bits.size() && ((bits[index / 64] >> (index % 64)) & 1U) != 0;
    }

    void mark(entt::entity entity) {
        const auto index = static_cast<std::size_t>(entt::to_entity(entity));
        if (index / 64 >= bits.size()) {
            bits.resize((index / 64) + 1, 0);
        }
        bits[index / 64] |= std::uint64_t{1} << (index % 64);
    }
};

struct NoLabels {};

// Shared lookup surface of the reach and route caches, keyed by either end.
// A cache with `Labels` repairs the keys passes read when its source's rows
// change, and drops the keys no pass read since the previous change.
template <typename Row, typename Cache, typename Labels = NoLabels>
class KeyedDerivedCache : public DerivedCacheBase<Row> {
public:
    using Entry = DerivedEntry<Row>;

    struct Kept : KeyedRows<Row> {
        Labels labels;
        bool read = false;
    };

    void refresh(entt::registry& registry) {
        const auto changes = this->sync(registry);
        if (changes.empty()) {
            check_kept_keys();
            return;
        }
        if constexpr (DerivedCacheBase<Row>::kReadsRows) {
            if (!changes.all) {
                repair_read_keys(changes.rows);
                check_kept_keys();
                return;
            }
        }
        forward_.clear();
        reverse_.clear();
    }

    // With both ends fixed the `to` end keys the lookup: games have fewer goals than walkers.
    [[nodiscard]] bool contains(entt::entity from, entt::entity to) {
        return contains_by_to(from, to);
    }

    // The same test, keyed by the end that stays fixed across the caller's tuples.
    [[nodiscard]] bool contains_by_from(entt::entity from, entt::entity to) {
        return this->registry().valid(from) && this->registry().valid(to) && keyed(from, true).has(to);
    }

    [[nodiscard]] bool contains_by_to(entt::entity from, entt::entity to) {
        return this->registry().valid(from) && this->registry().valid(to) && keyed(to, false).has(from);
    }

    [[nodiscard]] bool has_from(entt::entity from) {
        return !keyed(from, true).rows.empty();
    }

    [[nodiscard]] bool has_to(entt::entity to) {
        return !keyed(to, false).rows.empty();
    }

    [[nodiscard]] const Entry* find_entry(entt::entity from, entt::entity to, bool from_key = false) {
        if (!this->registry().valid(from) || !this->registry().valid(to)) {
            return nullptr;
        }
        const auto& rows = keyed(from_key ? from : to, from_key).rows;
        auto* found      = row_of(rows, from_key ? to : from, from_key);
        return found != nullptr && found->from == from && found->to == to ? found : nullptr;
    }

    template <typename Visit>
    void for_each_from(entt::entity from, const Visit& visit) {
        for (const auto& entry : keyed(from, true).rows) {
            visit(entry);
        }
    }

    template <typename Visit>
    void for_each_to(entt::entity to, const Visit& visit) {
        for (const auto& entry : keyed(to, false).rows) {
            visit(entry);
        }
    }

    // Cached keys, for both directions.
    [[nodiscard]] std::size_t cached_keys() const noexcept {
        return forward_.size() + reverse_.size();
    }

    // A kept key without counting it as read, so tests can corrupt it; null when not kept.
    [[nodiscard]] Kept* kept_key(entt::entity key, bool forward) {
        auto& keys       = forward ? forward_ : reverse_;
        const auto found = keys.find(key);
        return found == keys.end() ? nullptr : &found->second;
    }

protected:
    // The row whose other end is `other`, or the row after where it would be; null past the end.
    template <typename Rows>
    [[nodiscard]] auto* row_of(Rows& rows, entt::entity other, bool key_is_from) const {
        const auto found = std::ranges::lower_bound(rows,
                                                    creation_ordinal(this->registry(), other),
                                                    {},
                                                    derived_detail::other_end_ordinal(this->registry(), key_is_from));
        return found == rows.end() ? nullptr : &*found;
    }

private:
    void repair_read_keys(const std::vector<RowKeys::Row>& changed) {
        for (const bool forward : {true, false}) {
            auto& keys = forward ? forward_ : reverse_;
            std::erase_if(keys, [&](const auto& item) {
                return !item.second.read || !this->registry().valid(item.first);
            });
            for (auto& [key, kept] : keys) {
                kept.read = false;
                if (!static_cast<Cache*>(this)->repair(key, forward, kept, changed)) {
                    this->count_build();
                    build(key, forward, kept);
                }
            }
        }
    }

    // In a check build: every kept key matches a full search.
    void check_kept_keys() {
        if (!incremental_check_active()) {
            return;
        }
        for (const bool forward : {true, false}) {
            for (const auto& [key, kept] : forward ? forward_ : reverse_) {
                if (!this->registry().valid(key)) {
                    continue;
                }
                Kept fresh;
                build(key, forward, fresh);
                const auto [ours, theirs] = std::ranges::mismatch(kept.rows, fresh.rows, &Cache::same_row);
                if (ours == kept.rows.end() && theirs == fresh.rows.end()) {
                    continue;
                }
                const auto& row = ours != kept.rows.end() ? *ours : *theirs;
                fail_incremental_check("derived relation " + std::string(entt::type_name<Row>::value()),
                                       std::string(forward ? "forward" : "reverse") + " key " + keep_row_name(key) +
                                           " differs from a full search at row " + keep_row_name(row.from) +
                                           " -> " + keep_row_name(row.to));
            }
        }
    }

    void build(entt::entity key, bool forward, Kept& kept) {
        kept.rows.clear();
        kept.bits.clear();
        static_cast<Cache*>(this)->compute(key, forward, kept);
        derived_detail::sort_by_other_end(this->registry(), kept.rows, forward);
        for (const auto& entry : kept.rows) {
            kept.mark(forward ? entry.to : entry.from);
        }
    }

    const Kept& keyed(entt::entity key, bool forward) {
        auto& keys = forward ? forward_ : reverse_;
        if (const auto found = keys.find(key); found != keys.end()) {
            found->second.read = true;
            return found->second;
        }
        auto& kept = keys[key];
        kept.read  = true;
        if (this->registry().valid(key)) {
            this->count_build();
            build(key, forward, kept);
        }
        return kept;
    }

    std::unordered_map<entt::entity, Kept> forward_;
    std::unordered_map<entt::entity, Kept> reverse_;

    KeyedDerivedCache() = default;
    friend Cache;
};

// `closure(R)`: reach per key over `R`'s links or their reverse, the empty
// path included, so every end-trait carrier reaches itself.
template <typename Row>
class ClosureCache : public KeyedDerivedCache<Row, ClosureCache<Row>> {
public:
    using Kept = KeyedDerivedCache<Row, ClosureCache<Row>>::Kept;

    [[nodiscard]] static bool same_row(const DerivedEntry<Row>& left, const DerivedEntry<Row>& right) {
        return left.from == right.from && left.to == right.to;
    }

    void compute(entt::entity key, bool forward, Kept& kept) const {
        auto& rows         = kept.rows;
        const auto& source = this->source();
        std::vector<std::uint8_t> seen;
        derived_detail::slot(seen, key, std::uint8_t{0}) = 1;
        if (this->registry().template all_of<typename Row::FromTrait>(key)) {
            rows.push_back(DerivedEntry<Row>{key, key, Row{}});
        }
        std::vector<entt::entity> frontier{key};
        while (!frontier.empty()) {
            const auto at = frontier.back();
            frontier.pop_back();
            const auto step = [&](entt::entity next) {
                auto& visited = derived_detail::slot(seen, next, std::uint8_t{0});
                if (visited != 0) {
                    return;
                }
                visited = 1;
                frontier.push_back(next);
                rows.push_back(forward ? DerivedEntry<Row>{key, next, Row{}} : DerivedEntry<Row>{next, key, Row{}});
            };
            if (forward) {
                source.for_each_from(at, [&](const auto& entry) { step(entry.to); });
            } else {
                source.for_each_to(at, [&](const auto& entry) { step(entry.from); });
            }
        }
    }
};

// One entity's place in a route search. Labels compare by distance, then by
// the creation ordinal of the step, so the least label is the cheapest chain
// with the oldest step.
struct RouteLabel {
    static constexpr std::int64_t kUnreached = std::numeric_limits<std::int64_t>::max();
    static constexpr std::uint64_t kNoOrder  = std::numeric_limits<std::uint64_t>::max();

    std::int64_t distance = kUnreached;
    std::uint64_t order   = kNoOrder;  // ordinal of `step`
    entt::entity step     = entt::null;  // `next` toward a goal, or the first step from a source
    entt::entity parent   = entt::null;  // the other end of the row this label holds by

    [[nodiscard]] bool reached() const noexcept { return distance != kUnreached; }

    [[nodiscard]] bool before(const RouteLabel& other) const noexcept {
        return distance < other.distance || (distance == other.distance && order < other.order);
    }
};

// `shortest(R, by = f)`: integer Dijkstra per key, forward from a source or
// backward from a goal, with `next` ties broken by creation order.
//
// Forward, a label is (distance, first step) and the first step travels down
// the chain. Backward, `next` is chosen per entity and does not travel; a
// label's parent is its `next` when `next` is strictly closer, so `next`
// witnesses the distance wherever costs are positive. When rows change, a
// kept key is repaired from the changed rows; it is searched again in full
// only when a row its labels hold by was removed or got more expensive.
template <typename Row>
class RouteCache : public KeyedDerivedCache<Row, RouteCache<Row>, std::vector<RouteLabel>> {
public:
    using Kept   = KeyedDerivedCache<Row, RouteCache<Row>, std::vector<RouteLabel>>::Kept;
    using Labels = std::vector<RouteLabel>;

    static constexpr std::int64_t kMaxCost = std::numeric_limits<std::int32_t>::max();

    [[nodiscard]] static bool same_row(const DerivedEntry<Row>& left, const DerivedEntry<Row>& right) {
        return left.from == right.from && left.to == right.to && left.row.next == right.row.next &&
               left.row.distance == right.row.distance;
    }

    // Keys repaired without a full search.
    [[nodiscard]] std::size_t repairs() const noexcept {
        return repairs_;
    }

    // Entities taken from repair heaps.
    [[nodiscard]] std::size_t repair_visits() const noexcept {
        return repair_visits_;
    }

    void compute(entt::entity key, bool forward, Kept& kept) {
        auto& labels = kept.labels;
        labels.assign(labels.size(), RouteLabel{});
        begin_search();
        if (forward) {
            this->source().for_each_from(key, [&](const auto& entry) {
                if (const auto step = cost(entry.row); step <= kMaxCost) {
                    improve(labels, key, entry.to, seed(entry.to, step, key), true);
                }
            });
        } else {
            label(labels, key).distance = 0;
            push(0, 0, key);
        }
        (void)settle(labels, key, forward);
        for (const auto& [entity, was_reached] : changed_) {
            if (entity != key) {
                kept.rows.push_back(entry_of(labels, key, entity, forward));
            }
        }
    }

    // Repairs `kept` from the changed rows; false when the key needs a full search.
    [[nodiscard]] bool repair(entt::entity key,
                              bool forward,
                              Kept& kept,
                              const std::vector<RowKeys::Row>& changed) {
        auto& labels = kept.labels;
        // A reached entity that died leaves a row behind, and its index may already hold a newer entity.
        const auto lost = [&](entt::entity end) { return !this->registry().valid(end) && at(labels, end).reached(); };
        if (std::ranges::any_of(changed, [&](const auto& row) { return lost(row.first) || lost(row.second); })) {
            return false;
        }
        begin_search();
        repick_.clear();
        for (const auto& [from, to] : changed) {
            const auto* row = this->source().find_entry(from, to);
            if (!(forward ? seed_forward(labels, key, from, to, row) : seed_backward(labels, key, from, to, row))) {
                return false;
            }
        }
        repair_visits_ += settle(labels, key, forward);
        for (const auto entity : repick_) {
            repick_next(labels, entity);
        }
        patch_rows(kept, key, forward);
        ++repairs_;
        return true;
    }

private:
    struct Queued {
        std::int64_t distance = 0;
        std::uint64_t order   = 0;
        entt::entity entity   = entt::null;

        friend bool operator>(const Queued& left, const Queued& right) noexcept {
            return std::tie(left.distance, left.order) > std::tie(right.distance, right.order);
        }
    };

    [[nodiscard]] static std::int64_t cost(const Row::Source& row) {
        return std::max<std::int64_t>(0, Row::source_cost(row));
    }

    [[nodiscard]] std::uint64_t ordinal(entt::entity entity) const {
        return creation_ordinal(this->registry(), entity);
    }

    static RouteLabel& label(Labels& labels, entt::entity entity) {
        return derived_detail::slot(labels, entity, RouteLabel{});
    }

    [[nodiscard]] static RouteLabel at(const Labels& labels, entt::entity entity) {
        return derived_detail::at(labels, entity, RouteLabel{});
    }

    // Forward: the label a row from the key gives its head.
    [[nodiscard]] RouteLabel seed(entt::entity head, std::int64_t step, entt::entity key) const {
        return {.distance = step, .order = ordinal(head), .step = head, .parent = key};
    }

    void begin_search() {
        heap_.clear();
        changed_.clear();
        if (++epoch_ == 0) {
            std::ranges::fill(touched_, 0U);
            epoch_ = 1;
        }
    }

    void push(std::int64_t distance, std::uint64_t order, entt::entity entity) {
        heap_.push_back({.distance = distance, .order = order, .entity = entity});
        std::ranges::push_heap(heap_, std::greater<>{});
    }

    // Records the first change of `entity`'s label in this search, and whether it was reached before.
    void touch(const Labels& labels, entt::entity entity) {
        auto& seen = derived_detail::slot(touched_, entity, std::uint32_t{0});
        if (seen != epoch_) {
            seen = epoch_;
            changed_.emplace_back(entity, at(labels, entity).reached());
        }
    }

    // Takes `offer` for `head` when it is a lesser label. Backward, an equal
    // distance with an older step changes only `next`, so it is not queued.
    void improve(Labels& labels, entt::entity key, entt::entity head, const RouteLabel& offer, bool forward) {
        if (offer.distance > kMaxCost || (!forward && head == key)) {
            return;
        }
        const auto current = at(labels, head);
        if (!offer.before(current)) {
            return;
        }
        touch(labels, head);
        if (forward || offer.distance < current.distance) {
            label(labels, head) = offer;
            push(offer.distance, forward ? offer.order : 0, head);
            return;
        }
        auto& held = label(labels, head);
        held.order = offer.order;
        held.step  = offer.step;
        if (at(labels, offer.step).distance < offer.distance) {
            held.parent = offer.step;
        }
    }

    // Runs the heap until empty; returns how many entities it took.
    std::size_t settle(Labels& labels, entt::entity key, bool forward) {
        std::size_t visits = 0;
        while (!heap_.empty()) {
            std::ranges::pop_heap(heap_, std::greater<>{});
            const auto top = heap_.back();
            heap_.pop_back();
            const auto held = at(labels, top.entity);
            if (held.distance != top.distance || (forward && held.order != top.order)) {
                continue;
            }
            ++visits;
            if (forward) {
                this->source().for_each_from(top.entity, [&](const auto& entry) {
                    improve(labels,
                            key,
                            entry.to,
                            {.distance = held.distance + cost(entry.row),
                             .order    = held.order,
                             .step     = held.step,
                             .parent   = top.entity},
                            true);
                });
                continue;
            }
            const auto order = ordinal(top.entity);
            this->source().for_each_to(top.entity, [&](const auto& entry) {
                improve(labels,
                        key,
                        entry.from,
                        {.distance = held.distance + cost(entry.row),
                         .order    = order,
                         .step     = top.entity,
                         .parent   = top.entity},
                        false);
            });
        }
        return visits;
    }

    // A changed row `from -> to` toward the key; false when a label held by it got worse.
    [[nodiscard]] bool seed_backward(Labels& labels,
                                     entt::entity key,
                                     entt::entity from,
                                     entt::entity to,
                                     const RelationStore<typename Row::Source>::Entry* row) {
        if (from == key) {
            return true;
        }
        const auto held = at(labels, from);
        const auto rest = at(labels, to);
        RouteLabel offer;
        if (row != nullptr && rest.reached()) {
            offer = {.distance = rest.distance + cost(row->row), .order = ordinal(to), .step = to, .parent = to};
        }
        if (offer.distance <= kMaxCost && offer.before(held)) {
            improve(labels, key, from, offer, false);
            return true;
        }
        const bool worse = offer.distance > kMaxCost || offer.distance > held.distance;
        if (worse && held.parent == to) {
            return false;
        }
        if (worse && held.step == to) {
            repick_.push_back(from);
        }
        return true;
    }

    // A changed row `from -> to` away from the key; false when a label held by it got worse.
    [[nodiscard]] bool seed_forward(Labels& labels,
                                    entt::entity key,
                                    entt::entity from,
                                    entt::entity to,
                                    const RelationStore<typename Row::Source>::Entry* row) {
        const auto held = at(labels, to);
        RouteLabel offer;
        if (row != nullptr) {
            const auto step = cost(row->row);
            if (from == key && step <= kMaxCost) {
                offer = seed(to, step, key);
            }
            if (const auto tail = at(labels, from); tail.reached()) {
                const RouteLabel through{
                    .distance = tail.distance + step, .order = tail.order, .step = tail.step, .parent = from};
                offer = through.before(offer) ? through : offer;
            }
        }
        if (offer.distance <= kMaxCost && offer.before(held)) {
            improve(labels, key, to, offer, true);
            return true;
        }
        return held.parent != from || !held.before(offer);
    }

    // Backward: `entity`'s `next` lost its row or got dearer while its distance holds by another row.
    void repick_next(Labels& labels, entt::entity entity) {
        const auto held = at(labels, entity);
        if (!held.reached()) {
            return;
        }
        RouteLabel best = held;
        best.order      = RouteLabel::kNoOrder;
        this->source().for_each_from(entity, [&](const auto& entry) {
            const auto rest = at(labels, entry.to);
            if (!rest.reached() || rest.distance + cost(entry.row) != held.distance) {
                return;
            }
            if (const auto order = ordinal(entry.to); order < best.order) {
                best.order = order;
                best.step  = entry.to;
            }
        });
        if (best.step != held.step) {
            touch(labels, entity);
        }
        if (at(labels, best.step).distance < held.distance) {
            best.parent = best.step;
        }
        label(labels, entity) = best;
    }

    [[nodiscard]] DerivedEntry<Row> entry_of(const Labels& labels,
                                             entt::entity key,
                                             entt::entity entity,
                                             bool forward) const {
        const auto held = at(labels, entity);
        Row row{};
        row.next     = held.step;
        row.distance = static_cast<decltype(row.distance)>(held.distance);
        return forward ? DerivedEntry<Row>{key, entity, row} : DerivedEntry<Row>{entity, key, row};
    }

    // Rows follow the labels the repair changed: patched in place, or merged in when newly reached.
    void patch_rows(Kept& kept, entt::entity key, bool forward) {
        added_.clear();
        for (const auto& [entity, was_reached] : changed_) {
            if (entity == key) {
                continue;
            }
            auto fresh = entry_of(kept.labels, key, entity, forward);
            if (!was_reached) {
                added_.push_back(fresh);
                kept.mark(entity);
                continue;
            }
            auto* held = this->row_of(kept.rows, entity, forward);
            assert(held != nullptr && (forward ? held->to : held->from) == entity);
            held->row = fresh.row;
        }
        if (added_.empty()) {
            return;
        }
        derived_detail::sort_by_other_end(this->registry(), added_, forward);
        const auto first_new = static_cast<std::ptrdiff_t>(kept.rows.size());
        kept.rows.insert(kept.rows.end(), added_.begin(), added_.end());
        std::ranges::inplace_merge(kept.rows,
                                   kept.rows.begin() + first_new,
                                   {},
                                   derived_detail::other_end_ordinal(this->registry(), forward));
    }

    std::vector<Queued> heap_;
    std::vector<std::pair<entt::entity, bool>> changed_;  // entities whose label changed, and if they were reached
    std::vector<entt::entity> repick_;
    std::vector<DerivedEntry<Row>> added_;
    std::vector<std::uint32_t> touched_;
    std::uint32_t epoch_       = 0;
    std::size_t repairs_       = 0;
    std::size_t repair_visits_ = 0;
};

// `components(R)`: one union-find over every entity carrying the end trait,
// links taken both ways; each group is named by its oldest member.
template <typename Row>
class ComponentCache : public DerivedCacheBase<Row> {
public:
    using Entry = DerivedEntry<Row>;

    void refresh(entt::registry& registry) {
        if (!this->sync(registry).empty()) {
            built_ = false;
            return;
        }
        check_built();
    }

    [[nodiscard]] std::span<const Entry> rows() {
        build();
        return entries_;
    }

    [[nodiscard]] bool contains(entt::entity from, entt::entity to) {
        const auto* entry = member(from);
        return entry != nullptr && entry->to == to;
    }

    [[nodiscard]] const Entry* find_entry(entt::entity from, entt::entity to) {
        const auto* entry = member(from);
        return entry != nullptr && entry->to == to ? entry : nullptr;
    }

    [[nodiscard]] bool has_from(entt::entity from) {
        return member(from) != nullptr;
    }

    [[nodiscard]] bool has_to(entt::entity to) {
        return contains(to, to);
    }

    template <typename Visit>
    void for_each_from(entt::entity from, const Visit& visit) {
        if (const auto* entry = member(from)) {
            visit(*entry);
        }
    }

    template <typename Visit>
    void for_each_to(entt::entity to, const Visit& visit) {
        if (!has_to(to)) {
            return;
        }
        const auto group = position(to);
        for (auto index = group_begin_[group]; index < group_begin_[group + 1]; ++index) {
            visit(entries_[group_order_[index]]);
        }
    }

private:
    [[nodiscard]] std::uint32_t position(entt::entity entity) const {
        const auto index = derived_detail::at(positions_, entity, derived_detail::kNone);
        return index != derived_detail::kNone && entries_[index].from == entity ? index : derived_detail::kNone;
    }

    // In a check build: built components match a fresh build.
    void check_built() const {
        if (!built_ || !incremental_check_active()) {
            return;
        }
        auto fresh   = *this;
        fresh.built_ = false;
        fresh.build();
        if (!std::ranges::equal(fresh.entries_, entries_, {}, derived_detail::ends, derived_detail::ends)) {
            fail_incremental_check("derived relation", "components differ from a fresh build");
        }
    }

    const Entry* member(entt::entity entity) {
        build();
        const auto index = position(entity);
        return index == derived_detail::kNone ? nullptr : &entries_[index];
    }

    void build() {
        if (built_) {
            return;
        }
        built_ = true;
        this->count_build();
        const auto members =
            creation_ordered(this->registry(), this->registry().template view<typename Row::FromTrait>());
        const auto count = static_cast<std::uint32_t>(members.size());
        positions_.assign(positions_.size(), derived_detail::kNone);
        for (std::uint32_t index = 0; index < count; ++index) {
            derived_detail::slot(positions_, members[index], derived_detail::kNone) = index;
        }
        std::vector<std::uint32_t> parent(count);
        std::ranges::iota(parent, std::uint32_t{0});
        const auto find = [&](std::uint32_t at) {
            while (parent[at] != at) {
                parent[at] = parent[parent[at]];
                at         = parent[at];
            }
            return at;
        };
        this->source().for_each_live([&](const auto& entry) {
            const auto from = derived_detail::at(positions_, entry.from, derived_detail::kNone);
            const auto to   = derived_detail::at(positions_, entry.to, derived_detail::kNone);
            if (from == derived_detail::kNone || to == derived_detail::kNone) {
                return;
            }
            const auto left               = find(from);
            const auto right              = find(to);
            parent[std::max(left, right)] = std::min(left, right);
        });
        // The lowest position is the oldest member, so every root is its group's oldest.
        entries_.clear();
        group_begin_.assign(static_cast<std::size_t>(count) + 1, 0);
        for (std::uint32_t index = 0; index < count; ++index) {
            const auto root = find(index);
            entries_.push_back(Entry{members[index], members[root], Row{}});
            ++group_begin_[root + 1];
        }
        std::partial_sum(group_begin_.begin(), group_begin_.end(), group_begin_.begin());
        group_order_.assign(count, 0);
        auto next = group_begin_;
        for (std::uint32_t index = 0; index < count; ++index) {
            group_order_[next[find(index)]++] = index;
        }
    }

    std::vector<Entry> entries_;
    std::vector<std::uint32_t> positions_;
    std::vector<std::uint32_t> group_begin_;
    std::vector<std::uint32_t> group_order_;
    bool built_ = false;
};

template <DerivedRow Row>
DerivedRelation<Row>& derived_relation(entt::registry& registry) {
    auto* cache = registry.ctx().find<DerivedRelation<Row>>();
    if (cache == nullptr) {
        cache = &registry.ctx().emplace<DerivedRelation<Row>>();
    }
    cache->refresh(registry);
    return *cache;
}

namespace derived_detail {

template <typename Row>
struct Materialized {
    RelationStore<Row> store;
    std::uint64_t built_from = 0;
};

}  // namespace derived_detail

// Every row of a derived relation, for a relation derived from it.
template <DerivedRow Row>
const RelationStore<Row>& materialized_relation(entt::registry& registry) {
    auto& derived = derived_relation<Row>(registry);
    auto* cached  = registry.ctx().find<derived_detail::Materialized<Row>>();
    if (cached == nullptr) {
        cached = &registry.ctx().emplace<derived_detail::Materialized<Row>>();
    }
    if (cached->built_from == derived.revision()) {
        return cached->store;
    }
    cached->built_from = derived.revision();
    cached->store.clear();
    cached->store.compact();
    const auto add = [&](const DerivedEntry<Row>& entry) { cached->store.add(entry.from, entry.to, entry.row); };
    if constexpr (Row::kDerivation == Derivation::Components) {
        for (const auto& entry : derived.rows()) {
            add(entry);
        }
    } else {
        for (const auto member : creation_ordered(registry, registry.view<typename Row::FromTrait>())) {
            derived.for_each_from(member, add);
        }
    }
    return cached->store;
}

}  // namespace cactus::runtime::entt_backend
