#pragma once

#include "backends/cpp-entt/change_feeds.hpp"
#include "backends/cpp-entt/creation_order.hpp"
#include "backends/cpp-entt/field_fold_runs.hpp"
#include "backends/cpp-entt/perf_counters.hpp"
#include "backends/cpp-entt/relation_store.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <any>
#include <array>
#include <atomic>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cactus::runtime::entt_backend {

// The live entities of `entities`, oldest first and each once.
[[nodiscard]] inline std::vector<entt::entity> live_oldest_first(const entt::registry& registry,
                                                                 std::vector<entt::entity> entities) {
    std::erase_if(entities, [&](entt::entity entity) { return !registry.valid(entity); });
    sort_unique_in_creation_order(registry, entities);
    return entities;
}

// A run that re-evaluates this many units costs about as much as a whole run.
[[nodiscard]] inline bool keep_delta_too_large(std::size_t units, std::size_t domain) noexcept {
    return units * 4 > domain;
}

// Whether a run over `changed` of `domain` entities beats a whole run; `reader` holds
// at most what `domain` allows until its next run.
[[nodiscard]] inline bool delta_fits(ChangeFeeds& feeds, std::uint32_t reader, std::size_t changed, std::size_t domain) noexcept {
    feeds.limit(reader, domain);
    return !keep_delta_too_large(changed, domain);
}

// About how many entities `view` holds: exact for one trait, an upper bound for several.
template <typename View>
[[nodiscard]] std::size_t view_size_hint(const View& view) {
    if constexpr (requires { view.size_hint(); }) {
        return view.size_hint();
    } else {
        return view.size();
    }
}

// An element of a keep's tuple: an entity, as {entity, null}, or a relation row {from, to}.
struct KeepElement {
    entt::entity from = entt::null;
    entt::entity to   = entt::null;

    friend bool operator==(const KeepElement&, const KeepElement&) = default;
};

// Which tuples witness which kept rows of a relation keep. A tuple holds one element per
// binding; a keep over one binding's rows leaves the second empty. Each element of a pair
// finds the tuples it witnesses through, even after its partners changed.
class KeepWitnesses {
public:
    using Key = std::uint64_t;

    static constexpr Key kNone = ~Key{0};

    struct Tuple {
        Key first  = kNone;
        Key second = kNone;

        friend bool operator==(const Tuple&, const Tuple&) = default;
        friend auto operator<=>(const Tuple&, const Tuple&) = default;
    };

    [[nodiscard]] static Key key(entt::entity from, entt::entity to) noexcept {
        return (Key{entt::to_integral(from)} << 32U) | Key{entt::to_integral(to)};
    }

    [[nodiscard]] static Key key(const KeepElement& element) noexcept {
        return key(element.from, element.to);
    }

    [[nodiscard]] static std::pair<entt::entity, entt::entity> ends(Key key) noexcept {
        return {entt::entity{static_cast<entt::id_type>(key >> 32U)},
                entt::entity{static_cast<entt::id_type>(key & 0xFFFFFFFFU)}};
    }

    [[nodiscard]] static KeepElement element(Key key) noexcept {
        const auto [from, to] = ends(key);
        return {.from = from, .to = to};
    }

    // Tuple `source` now witnesses `kept`, or nothing.
    void move(const Tuple& source, std::optional<Key> kept) {
        const auto found = produced_.find(source);
        const auto old   = found == produced_.end() ? std::nullopt : std::optional<Key>{found->second};
        if (old == kept) {
            return;
        }
        if (old.has_value()) {
            note(*old);
            release(*old);
        }
        if (!kept.has_value()) {
            produced_.erase(found);
            unindex(source);
            return;
        }
        note(*kept);
        ++counts_[*kept];
        if (old.has_value()) {
            found->second = *kept;
        } else {
            produced_.emplace(source, *kept);
            index(source);
        }
    }

    // A full run's witness after `clear`: unlike `move`, it reports no change.
    void add(const Tuple& source, Key kept) {
        const auto [found, made] = produced_.try_emplace(source, kept);
        if (!made) {
            if (found->second == kept) {
                return;
            }
            release(found->second);
            found->second = kept;
        } else {
            index(source);
        }
        ++counts_[kept];
    }

    [[nodiscard]] bool witnessed(Key kept) const {
        return counts_.contains(kept);
    }

    // The tuples with `element` on `side` that witness a row.
    template <typename Visit>
    void for_each_tuple_of(std::size_t side, Key element, const Visit& visit) const {
        const auto [first, last] = partners_[side].equal_range(element);
        for (auto found = first; found != last; ++found) {
            visit(side == 0 ? Tuple{.first = element, .second = found->second}
                            : Tuple{.first = found->second, .second = element});
        }
    }

    // Kept rows whose witnessed state the moves since the last call changed, with their state before them.
    [[nodiscard]] std::vector<std::pair<Key, bool>> take_touched() {
        touched_order_.clear();
        return std::exchange(touched_, {});
    }

    void clear() {
        produced_.clear();
        counts_.clear();
        touched_.clear();
        touched_order_.clear();
        for (auto& partners : partners_) {
            partners.clear();
        }
    }

private:
    struct TupleHash {
        [[nodiscard]] std::size_t operator()(const Tuple& tuple) const noexcept {
            return std::hash<Key>{}(tuple.first ^ (tuple.second * 0x9E3779B97F4A7C15ULL));
        }
    };

    void note(Key kept) {
        if (touched_order_.insert(kept).second) {
            touched_.emplace_back(kept, counts_.contains(kept));
        }
    }

    void release(Key kept) {
        if (--counts_[kept] == 0) {
            counts_.erase(kept);
        }
    }

    void index(const Tuple& tuple) {
        if (tuple.second != kNone) {
            partners_[0].emplace(tuple.first, tuple.second);
            partners_[1].emplace(tuple.second, tuple.first);
        }
    }

    static void unlink(std::unordered_multimap<Key, Key>& partners, Key element, Key partner) {
        const auto [first, last] = partners.equal_range(element);
        const auto found = std::find_if(first, last, [&](const auto& entry) { return entry.second == partner; });
        if (found != last) {
            partners.erase(found);
        }
    }

    void unindex(const Tuple& tuple) {
        if (tuple.second != kNone) {
            unlink(partners_[0], tuple.first, tuple.second);
            unlink(partners_[1], tuple.second, tuple.first);
        }
    }

    std::unordered_map<Tuple, Key, TupleHash> produced_;
    std::unordered_map<Key, std::uint32_t> counts_;
    std::array<std::unordered_multimap<Key, Key>, 2> partners_;
    std::vector<std::pair<Key, bool>> touched_;
    std::unordered_set<Key> touched_order_;
};

// Full run: a row the body appended to `kept` past `before` gains `source` as a witness.
template <typename Source, typename Entry>
void witness_kept_row(KeepWitnesses& witnesses, const Source& source, const std::vector<Entry>& kept, std::size_t before) {
    if (kept.size() > before) {
        witnesses.add({.first = KeepWitnesses::key(source.from, source.to)},
                      KeepWitnesses::key(kept.back().from, kept.back().to));
    }
}

// A relation keep's witnesses between runs.
struct KeepRowState {
    KeepWitnesses witnesses;
    bool built = false;
};

// What a witnessed keep's delta run changes. `updated` holds rows still kept whose values a
// re-evaluated tuple may have changed; it stays empty for rows without fields.
template <typename Entry>
struct KeepRowChanges {
    std::vector<Entry> added;
    std::vector<std::pair<entt::entity, entt::entity>> removed;
    std::vector<Entry> updated;
};

namespace keep_detail {

// The rows re-evaluated tuples keep, in walk order: each row's first and last values.
template <typename Entry>
struct KeptInOrder {
    std::unordered_map<KeepWitnesses::Key, std::pair<Entry, Entry>> values;
    std::vector<KeepWitnesses::Key> order;

    // The key of the row `body` appended to `kept`, if it appended one.
    template <typename Body>
    std::optional<KeepWitnesses::Key> run(std::vector<Entry>& kept, const Body& body) {
        const auto before = kept.size();
        body();
        if (kept.size() == before) {
            return std::nullopt;
        }
        const auto& row = kept.back();
        const auto key  = KeepWitnesses::key(row.from, row.to);
        const auto [found, made] = values.try_emplace(key, row, row);
        if (made) {
            order.push_back(key);
        } else {
            found->second.second = row;
        }
        return key;
    }

    [[nodiscard]] KeepRowChanges<Entry> changes(KeepWitnesses& witnesses) const {
        KeepRowChanges<Entry> changes;
        std::unordered_set<KeepWitnesses::Key> gained;
        for (const auto& [row, before] : witnesses.take_touched()) {
            const bool now = witnesses.witnessed(row);
            if (before && !now) {
                changes.removed.push_back(KeepWitnesses::ends(row));
            }
            if (!before && now) {
                gained.insert(row);
            }
        }
        for (const auto row : order) {
            if (gained.contains(row)) {
                changes.added.push_back(values.at(row).first);
            } else if constexpr (!std::is_empty_v<decltype(Entry::row)>) {
                changes.updated.push_back(values.at(row).second);
            }
        }
        return changes;
    }
};

}  // namespace keep_detail

// Re-evaluates the source rows in `changed`, oldest row first, through
// `passes` and `body` (which appends to `kept`), and moves their witnesses.
template <typename Entry, typename Store, typename Passes, typename Body>
[[nodiscard]] KeepRowChanges<Entry> keep_row_delta(const Store& rows,
                                                   KeepWitnesses& witnesses,
                                                   std::vector<std::pair<entt::entity, entt::entity>> changed,
                                                   const Passes& passes,
                                                   const Body& body,
                                                   std::vector<Entry>& kept) {
    std::ranges::sort(changed);
    const auto repeats = std::ranges::unique(changed);
    changed.erase(repeats.begin(), repeats.end());
    using Source = std::remove_cvref_t<decltype(*rows.find_entry(entt::entity{}, entt::entity{}))>;
    struct Changed {
        std::size_t position = 0;  // 0 for a row that is gone
        entt::entity from   = entt::null;
        entt::entity to     = entt::null;
        const Source* entry = nullptr;
    };
    std::vector<Changed> ordered;
    ordered.reserve(changed.size());
    for (const auto& [from, to] : changed) {
        const auto* entry = rows.find_entry(from, to);
        ordered.push_back({.position = entry == nullptr ? std::size_t{0} : rows.order_of(*entry) + 1,
                           .from     = from,
                           .to       = to,
                           .entry    = entry});
    }
    std::ranges::stable_sort(ordered, {}, &Changed::position);
    keep_detail::KeptInOrder<Entry> rows_kept;
    for (const auto& [position, from, to, entry] : ordered) {
        std::optional<KeepWitnesses::Key> witnessed;
        if (entry != nullptr && passes(*entry)) {
            witnessed = rows_kept.run(kept, [&] { body(*entry); });
        }
        witnesses.move({.first = KeepWitnesses::key(from, to)}, witnessed);
    }
    return rows_kept.changes(witnesses);
}

// A witnessed keep's changes: rows that lost their last witness, then rows that gained their
// first, in the order a whole run would add them, then new values of rows still kept.
template <typename Entry>
void apply_relation_keep_changes(entt::registry& registry, const KeepRowChanges<Entry>& changes) {
    using Row   = decltype(Entry::row);
    auto& store = uncompacted_relation_store<Row>(registry);
    for (const auto& [from, to] : changes.removed) {
        store.erase(from, to);
    }
    for (const auto& kept : changes.added) {
        if (valid_relation_ends<Row>(registry, kept.from, kept.to)) {
            store.add(kept.from, kept.to, kept.row);
        }
    }
    for (const auto& kept : changes.updated) {
        if (store.contains(kept.from, kept.to)) {
            store.add(kept.from, kept.to, kept.row);
        }
    }
}

// Re-evaluates the tuples a change may have moved: each seed still in its binding with its current
// partners, and the tuples that witnessed a row through it. `partners(side, element, visit)` visits the
// elements the join links to `element` on the other side; `position(side, element)` is the
// element's walk position, or nullopt when it left its binding; `evaluate(first, second)`
// appends the tuple's kept row when `where:` holds. Tuples run in the full run's order: by the
// first element's position, then the second's. Nullopt when more than `limit` tuples would run.
template <typename Entry, typename Partners, typename Position, typename Evaluate>
[[nodiscard]] std::optional<KeepRowChanges<Entry>> keep_tuple_delta(KeepWitnesses& witnesses,
                                                                    std::array<std::vector<KeepElement>, 2> seeds,
                                                                    std::size_t limit,
                                                                    const Partners& partners,
                                                                    const Position& position,
                                                                    const Evaluate& evaluate,
                                                                    std::vector<Entry>& kept) {
    using Tuple = KeepWitnesses::Tuple;
    std::vector<Tuple> tuples;
    for (std::size_t side = 0; side < seeds.size(); ++side) {
        auto& elements = seeds.at(side);
        std::ranges::sort(elements, {}, [](const KeepElement& element) { return KeepWitnesses::key(element); });
        const auto repeats = std::ranges::unique(elements);
        elements.erase(repeats.begin(), repeats.end());
        for (const auto& seed : elements) {
            const auto key = KeepWitnesses::key(seed);
            witnesses.for_each_tuple_of(side, key, [&](const Tuple& tuple) { tuples.push_back(tuple); });
            if (position(side, seed).has_value()) {
                partners(side, seed, [&](const KeepElement& partner) {
                    const auto other = KeepWitnesses::key(partner);
                    tuples.push_back(side == 0 ? Tuple{.first = key, .second = other}
                                               : Tuple{.first = other, .second = key});
                });
            }
            if (tuples.size() > limit) {
                return std::nullopt;
            }
        }
    }
    std::ranges::sort(tuples);
    const auto repeats = std::ranges::unique(tuples);
    tuples.erase(repeats.begin(), repeats.end());
    struct Ordered {
        std::uint64_t first  = 0;  // 0 for a tuple with an element that left its binding
        std::uint64_t second = 0;
        Tuple tuple;
    };
    std::vector<Ordered> ordered;
    ordered.reserve(tuples.size());
    for (const auto& tuple : tuples) {
        const auto first  = position(std::size_t{0}, KeepWitnesses::element(tuple.first));
        const auto second = position(std::size_t{1}, KeepWitnesses::element(tuple.second));
        const bool live   = first.has_value() && second.has_value();
        ordered.push_back({.first = live ? *first + 1 : 0, .second = live ? *second + 1 : 0, .tuple = tuple});
    }
    std::ranges::stable_sort(ordered, {}, [](const Ordered& entry) { return std::pair{entry.first, entry.second}; });
    keep_detail::KeptInOrder<Entry> rows_kept;
    for (const auto& [first, second, tuple] : ordered) {
        std::optional<KeepWitnesses::Key> witnessed;
        if (first != 0) {
            witnessed = rows_kept.run(kept, [&] {
                evaluate(KeepWitnesses::element(tuple.first), KeepWitnesses::element(tuple.second));
            });
        }
        witnesses.move(tuple, witnessed);
    }
    return rows_kept.changes(witnesses);
}

// The equality key of one binding of a pair keep, per entity.
template <typename Key>
class KeepKeyIndex {
public:
    struct Hash {
        [[nodiscard]] std::size_t operator()(const Key& key) const noexcept {
            std::size_t seed = 0;
            std::apply(
                [&](const auto&... part) {
                    ((seed ^= std::hash<std::decay_t<decltype(part)>>{}(part) + 0x9E3779B97F4A7C15ULL + (seed << 6U) +
                              (seed >> 2U)),
                     ...);
                },
                key);
            return seed;
        }
    };

    // Sets `entity`'s key, or forgets the entity when `key` is empty; returns its previous key.
    std::optional<Key> assign(entt::entity entity, const std::optional<Key>& key) {
        std::optional<Key> previous;
        if (const auto found = keys_.find(entity); found != keys_.end()) {
            previous     = found->second;
            auto& bucket = members_[found->second];
            std::erase(bucket, entity);
            if (bucket.empty()) {
                members_.erase(found->second);
            }
            keys_.erase(found);
        }
        if (key.has_value()) {
            keys_.emplace(entity, *key);
            members_[*key].push_back(entity);
        }
        return previous;
    }

    template <typename Visit>
    void for_each(const Key& key, const Visit& visit) const {
        if (const auto found = members_.find(key); found != members_.end()) {
            for (const auto entity : found->second) {
                visit(entity);
            }
        }
    }

    void clear() noexcept {
        members_.clear();
        keys_.clear();
    }

private:
    std::unordered_map<Key, std::vector<entt::entity>, Hash> members_;
    std::unordered_map<entt::entity, Key> keys_;
};

// The keys of both bindings of a delta pair keep: its units' and the other binding's.
template <typename Key>
struct KeepPairIndexes {
    KeepKeyIndex<Key> units;
    KeepKeyIndex<Key> others;
    bool built = false;
};

template <std::size_t Keep, typename State>
struct KeepStateSlot {
    State state;
};

// State one keep rule carries between runs, per registry.
template <std::size_t Keep, typename State>
State& keep_state(entt::registry& registry) {
    if (auto* slot = registry.ctx().find<KeepStateSlot<Keep, State>>()) {
        return slot->state;
    }
    return registry.ctx().emplace<KeepStateSlot<Keep, State>>().state;
}

// Rebuilds both key indexes from whole snapshots.
template <typename Key, typename UnitKey, typename OtherKey>
void rebuild_keep_pair_indexes(KeepPairIndexes<Key>& indexes,
                               std::span<const entt::entity> units,
                               std::span<const entt::entity> others,
                               const UnitKey& unit_key,
                               const OtherKey& other_key) {
    indexes.units.clear();
    indexes.others.clear();
    for (const auto unit : units) {
        (void)indexes.units.assign(unit, unit_key(unit));
    }
    for (const auto other : others) {
        (void)indexes.others.assign(other, other_key(other));
    }
    indexes.built = true;
}

// The units whose rows may differ: changed units, and the units an entity of
// the other binding matched before or matches now. Live ones, oldest first.
template <typename Key, typename InUnit, typename UnitKey, typename InOther, typename OtherKey>
[[nodiscard]] std::vector<entt::entity> keep_pair_units(const entt::registry& registry,
                                                        KeepPairIndexes<Key>& indexes,
                                                        std::span<const entt::entity> dirty,
                                                        const InUnit& in_unit,
                                                        const UnitKey& unit_key,
                                                        const InOther& in_other,
                                                        const OtherKey& other_key) {
    std::vector<entt::entity> units;
    for (const auto entity : dirty) {
        const bool member = in_unit(entity);
        const auto old    = indexes.units.assign(entity, member ? std::optional<Key>{unit_key(entity)} : std::nullopt);
        if (member || old.has_value()) {
            units.push_back(entity);
        }
    }
    const auto add_partners = [&](const Key& key) {
        indexes.units.for_each(key, [&](entt::entity unit) { units.push_back(unit); });
    };
    for (const auto entity : dirty) {
        const auto key = in_other(entity) ? std::optional<Key>{other_key(entity)} : std::nullopt;
        if (const auto old = indexes.others.assign(entity, key); old.has_value()) {
            add_partners(*old);
        }
        if (key.has_value()) {
            add_partners(*key);
        }
    }
    return live_oldest_first(registry, std::move(units));
}

// The other binding's entities that match some of `units`, oldest first.
template <typename Key, typename UnitKey>
[[nodiscard]] std::vector<entt::entity> keep_pair_partners(const entt::registry& registry,
                                                           const KeepPairIndexes<Key>& indexes,
                                                           std::span<const entt::entity> units,
                                                           const UnitKey& unit_key) {
    std::vector<entt::entity> partners;
    for (const auto unit : units) {
        indexes.others.for_each(unit_key(unit), [&](entt::entity other) { partners.push_back(other); });
    }
    sort_unique_in_creation_order(registry, partners);
    return partners;
}

// The entities of `units` that `member` accepts, in `units`' order.
template <typename Member>
[[nodiscard]] std::vector<entt::entity> keep_units_where(std::span<const entt::entity> units, const Member& member) {
    std::vector<entt::entity> kept;
    std::ranges::copy_if(units, std::back_inserter(kept), member);
    return kept;
}

// The carriers of `Trait` among `units` this run doesn't keep, in `units`' order.
template <typename Trait, typename Kept>
[[nodiscard]] std::vector<entt::entity> leaving_carriers_among(const entt::registry& registry,
                                                              const Kept& kept,
                                                              std::span<const entt::entity> units) {
    std::vector<entt::entity> leaving;
    for (const auto unit : units) {
        if (registry.all_of<Trait>(unit) && !kept(unit)) {
            leaving.push_back(unit);
        }
    }
    return leaving;
}

// Touches `slots` when a handler returns, after every write it made.
class KeepTouchOnExit {
public:
    KeepTouchOnExit(ChangeFeeds& feeds, std::span<const std::uint32_t> slots) noexcept
        : feeds_(&feeds), slots_(slots) {}
    KeepTouchOnExit(const KeepTouchOnExit&)            = delete;
    KeepTouchOnExit& operator=(const KeepTouchOnExit&) = delete;
    KeepTouchOnExit(KeepTouchOnExit&&)                 = delete;
    KeepTouchOnExit& operator=(KeepTouchOnExit&&)      = delete;
    // A lost touch would leave a keep stale, so a failure here ends the program.
    ~KeepTouchOnExit() {
        try {
            for (const auto slot : slots_) {
                feeds_->touch(slot);
            }
        } catch (...) {
            std::terminate();
        }
    }

private:
    ChangeFeeds* feeds_;
    std::span<const std::uint32_t> slots_;
};

// ── Check mode ─────────────────────────────────────────────────────────────
// A skipped keep run is checked by evaluating it fully: the world must
// already hold exactly what that run would keep.

// ── Incremental phase handlers ─────────────────────────────────────────────

// Off, every keep and every delta and full handler runs whole: a test's reference world.
[[nodiscard]] inline bool& incremental_runs_enabled() noexcept {
    static bool enabled = true;
    return enabled;
}

// While a handler runs whole to check a skipped or narrowed run: its rule's name.
[[nodiscard]] inline std::string_view& handler_check_rule() noexcept {
    thread_local std::string_view rule;
    return rule;
}

[[nodiscard]] inline bool handler_check_active() noexcept {
    return !handler_check_rule().empty();
}

// A check run's writes compare; its work is not the program's, so it is not counted.
class HandlerCheckRun {
public:
    explicit HandlerCheckRun(std::string_view rule) noexcept : previous_(std::exchange(handler_check_rule(), rule)) {
#ifdef CACTUS_RAYLIB_FAKE
        previous_counters_ = std::exchange(task_perf_counters(), &scratch_);
#endif
    }
    HandlerCheckRun(const HandlerCheckRun&)            = delete;
    HandlerCheckRun& operator=(const HandlerCheckRun&) = delete;
    HandlerCheckRun(HandlerCheckRun&&)                 = delete;
    HandlerCheckRun& operator=(HandlerCheckRun&&)      = delete;
    ~HandlerCheckRun() {
        handler_check_rule() = previous_;
#ifdef CACTUS_RAYLIB_FAKE
        task_perf_counters() = previous_counters_;
#endif
    }

private:
    std::string_view previous_;
#ifdef CACTUS_RAYLIB_FAKE
    PerfCounters scratch_;
    PerfCounters* previous_counters_ = nullptr;
#endif
};

template <typename Value>
[[nodiscard]] bool same_kept_value(const Value& left, const Value& right) {
    if constexpr (std::equality_comparable<Value>) {
        return left == right;
    } else if constexpr (std::is_trivially_copyable_v<Value>) {
        return std::memcmp(&left, &right, sizeof(Value)) == 0;
    } else {
        return true;
    }
}

// Stores `value` in `target` and reports whether that changed it. A type without `==` compares
// its bytes (raylib's Color and vectors have none); any other type always changes.
template <typename Target, typename Value>
[[nodiscard]] bool assign_changed(Target& target, Value&& value) {
    if constexpr (!std::equality_comparable<Target> && !std::is_trivially_copyable_v<Target>) {
        target = std::forward<Value>(value);
        return true;
    } else {
        Target next = std::forward<Value>(value);
        if (same_kept_value(next, target)) {
            return false;
        }
        target = std::move(next);
        return true;
    }
}

// A changed write of `field` (spelled `Trait.field`) on `entity`. In a check run it fails:
// the run it checks should already have written that value.
inline void touch_changed_field(ChangeFeeds& feeds,
                                std::uint32_t slot,
                                entt::entity entity,
                                std::optional<std::uint32_t> writer,
                                [[maybe_unused]] std::string_view field) {
#ifdef CACTUS_INCREMENTAL_CHECK
    if (handler_check_active()) {
        throw IncrementalCheckFailure("handler check: rule " + std::string(handler_check_rule()) + ": field " +
                                      std::string(field) + " of entity " +
                                      std::to_string(entt::to_integral(entity)) + " differs from a run over every row");
    }
#endif
    feeds.touch(slot, entity, writer);
}

// How a keep or phase handler run starts. A keep passes the version of what it keeps.
struct UnitRun {
    bool delta      = false;
    bool full_check = false;
    std::optional<std::uint64_t> output;
};

struct UnitRunStart {
    bool unchanged = false;  // nothing it reads, writes or keeps changed since its last run
    bool whole     = false;  // first run, too many changes, or something else changed what it keeps
    // A delta run's changed entities, unordered and maybe destroyed; nullopt for a whole run.
    std::optional<std::vector<entt::entity>> dirty;
    std::vector<RowKeys::Row> rows;  // a delta run's changed relation rows
};

// Takes the changes since a unit's last run and starts the next one. A check run
// and every run with incremental runs off keep no books.
[[nodiscard]] inline UnitRunStart start_unit_run(ChangeFeeds& feeds, std::uint32_t unit, const UnitRun& run) {
    if (run.full_check) {
        return {.whole = run.output.has_value() && feeds.output_changed(unit, *run.output)};
    }
    if (!incremental_runs_enabled()) {
        return {.whole = true};
    }
    auto changes = feeds.take(unit);
    UnitRunStart start{.whole = changes.all || (run.output.has_value() && feeds.output_changed(unit, *run.output))};
    start.unchanged = !start.whole && changes.empty();
    if (run.output.has_value()) {
        feeds.record_output(unit, *run.output);
    }
    if (start.unchanged) {
        return start;
    }
    if (run.output.has_value()) {
        count_keep_run();
        if (!run.delta || start.whole) {
            count_whole_keep_run();
        }
    }
    if (run.delta && !start.whole) {
        start.dirty = std::move(changes.entities);
        start.rows  = std::move(changes.rows);
    }
    return start;
}

[[noreturn]] inline void fail_keep_check(std::string_view rule, std::string_view row, std::string_view problem) {
    throw IncrementalCheckFailure("keep check: rule " + std::string(rule) + ": row " + std::string(row) + " " +
                           std::string(problem));
}

// A delta run in check mode first runs the keep again in full; that run only records its result here.
[[nodiscard]] inline bool& keep_full_check_flag() noexcept {
    thread_local bool active = false;
    return active;
}

[[nodiscard]] inline bool keep_full_check_active() noexcept {
    return keep_full_check_flag();
}

class KeepFullCheck {
public:
    KeepFullCheck() noexcept : previous_(std::exchange(keep_full_check_flag(), true)) {}
    KeepFullCheck(const KeepFullCheck&)            = delete;
    KeepFullCheck& operator=(const KeepFullCheck&) = delete;
    KeepFullCheck(KeepFullCheck&&)                 = delete;
    KeepFullCheck& operator=(KeepFullCheck&&)      = delete;
    ~KeepFullCheck() { keep_full_check_flag() = previous_; }

private:
    bool previous_;
};

[[nodiscard]] inline std::any& keep_check_expected() noexcept {
    thread_local std::any expected;
    return expected;
}

[[nodiscard]] inline std::string keep_row_name(entt::entity from, entt::entity to) {
    return "(" + std::to_string(entt::to_integral(from)) + ", " + std::to_string(entt::to_integral(to)) + ")";
}

// Stands for the range check of a kept trait with no ranged field; any other check returns a value's fault, if any.
struct NoRangeCheck {};

template <typename Trait, typename Check>
[[nodiscard]] bool passes_quietly(const entt::registry& registry, const Trait& value, const Check& check) {
    if constexpr (std::is_same_v<Check, NoRangeCheck>) {
        return true;
    } else {
        return !check(registry, value).has_value();
    }
}

// A trait keep's full result: `kept` carriers and no `leaving` ones. When the
// keep sets fields, `same` compares the fields it sets. A value that fails `check` now
// may have failed when its run applied, so its recipient proves nothing.
template <typename Trait, typename Kept, typename Same, typename Check = NoRangeCheck>
void check_kept_unchanged(const entt::registry& registry,
                          const std::vector<Kept>& kept,
                          std::span<const entt::entity> leaving,
                          std::string_view rule,
                          const Same& same,
                          const Check& check = {}) {
    if (!leaving.empty()) {
        fail_keep_check(rule, keep_row_name(leaving.front()), "is still kept after a skipped run");
    }
    for (const auto& target : kept) {
        if constexpr (std::is_same_v<Kept, entt::entity>) {
            if (!registry.all_of<Trait>(target) && passes_quietly(registry, Trait{}, check)) {
                fail_keep_check(rule, keep_row_name(target), "is missing after a skipped run");
            }
        } else {
            const auto* current = registry.try_get<Trait>(target.first);
            if ((current != nullptr && same(*current, target.second)) ||
                !passes_quietly(registry, target.second, check)) {
                continue;
            }
            fail_keep_check(rule,
                            keep_row_name(target.first),
                            current == nullptr ? "is missing after a skipped run" : "has stale values after a skipped run");
        }
    }
}

// What a full run of a trait keep keeps, as the delta check compares it.
template <typename Kept>
struct KeptTraitResult {
    std::vector<Kept> kept;
    std::vector<entt::entity> leaving;
};

[[nodiscard]] inline entt::entity kept_target(entt::entity target) noexcept {
    return target;
}

template <typename Trait>
[[nodiscard]] entt::entity kept_target(const std::pair<entt::entity, Trait>& target) noexcept {
    return target.first;
}

// A trait keep's delta run over `units` against its full run: the same
// targets and values among the units, and the world already right elsewhere.
template <typename Trait, typename Kept, typename Same, typename Check = NoRangeCheck>
void check_kept_delta(const entt::registry& registry,
                      const KeptTraitResult<Kept>& full,
                      const KeptTraitResult<Kept>& delta,
                      std::span<const entt::entity> units,
                      std::string_view rule,
                      const Same& same,
                      const Check& check = {}) {
    const std::unordered_set<entt::entity> unit_set(units.begin(), units.end());
    const auto of_units = [&](const Kept& target) { return unit_set.contains(kept_target(target)); };
    std::vector<Kept> outside;
    std::ranges::copy_if(full.kept, std::back_inserter(outside), std::not_fn(of_units));
    check_kept_unchanged<Trait>(registry, outside, {}, rule, same, check);
    std::vector<Kept> full_units;
    std::vector<Kept> delta_units;
    std::ranges::copy_if(full.kept, std::back_inserter(full_units), of_units);
    std::ranges::copy_if(delta.kept, std::back_inserter(delta_units), of_units);
    const auto equal = [&](const Kept& left, const Kept& right) {
        if constexpr (std::is_same_v<Kept, entt::entity>) {
            return left == right;
        } else {
            return left.first == right.first && same(left.second, right.second);
        }
    };
    const auto mismatch = std::ranges::mismatch(full_units, delta_units, equal);
    if (mismatch.in1 != full_units.end()) {
        fail_keep_check(rule, keep_row_name(kept_target(*mismatch.in1)), "differs after a delta run");
    }
    if (mismatch.in2 != delta_units.end()) {
        fail_keep_check(rule, keep_row_name(kept_target(*mismatch.in2)), "is extra after a delta run");
    }
    const auto missing = [&](const std::vector<entt::entity>& from, const std::vector<entt::entity>& in) {
        return std::ranges::find_if(from, [&](entt::entity entity) { return !std::ranges::contains(in, entity); });
    };
    if (const auto stale = missing(full.leaving, delta.leaving); stale != full.leaving.end()) {
        fail_keep_check(rule, keep_row_name(*stale), "is still kept after a delta run");
    }
    if (const auto dropped = missing(delta.leaving, full.leaving); dropped != delta.leaving.end()) {
        fail_keep_check(rule, keep_row_name(*dropped), "is dropped by a delta run");
    }
}

// Outside the units of a delta run, the store must already hold exactly what the full run keeps.
// `when` names the run in a failure.
template <typename Entry>
void check_relation_rows_outside(entt::registry& registry,
                                 const std::vector<Entry>& full,
                                 const std::unordered_set<entt::entity>& units,
                                 bool from_end,
                                 std::string_view rule,
                                 std::string_view when = "outside a delta run") {
    using Row          = decltype(Entry::row);
    const auto& store  = relation_store<Row>(registry);
    const auto problem = [&](std::string_view what) { return std::string(what) + " " + std::string(when); };
    std::unordered_set<KeepWitnesses::Key> selected;
    for (const auto& entry : full) {
        selected.insert(KeepWitnesses::key(entry.from, entry.to));
        if (units.contains(from_end ? entry.from : entry.to) || !valid_relation_ends<Row>(registry, entry.from, entry.to)) {
            continue;
        }
        const auto* current = store.find(entry.from, entry.to);
        if (current == nullptr) {
            fail_keep_check(rule, keep_row_name(entry.from, entry.to), problem("is missing"));
        }
        if (!same_kept_value(*current, entry.row)) {
            fail_keep_check(rule, keep_row_name(entry.from, entry.to), problem("has stale values"));
        }
    }
    for (const auto& entry : store.rows()) {
        if (!units.contains(from_end ? entry.from : entry.to) &&
            !selected.contains(KeepWitnesses::key(entry.from, entry.to))) {
            fail_keep_check(rule, keep_row_name(entry.from, entry.to), problem("is still kept"));
        }
    }
}

// A relation keep's full result: exactly `rows`, with their values.
template <typename Entry>
void check_relation_keep_unchanged(entt::registry& registry, const std::vector<Entry>& rows, std::string_view rule) {
    check_relation_rows_outside(registry, rows, {}, true, rule, "after a skipped run");
}

// A relation keep's delta run over the rows of `units` against its full run.
template <typename Entry>
void check_relation_delta(entt::registry& registry,
                          const std::vector<Entry>& full,
                          const std::vector<Entry>& delta,
                          std::span<const entt::entity> units,
                          bool from_end,
                          std::string_view rule) {
    using Row = decltype(Entry::row);
    const std::unordered_set<entt::entity> unit_set(units.begin(), units.end());
    check_relation_rows_outside(registry, full, unit_set, from_end, rule);
    const auto of_units = [&](const Entry& entry) {
        return unit_set.contains(from_end ? entry.from : entry.to) &&
               valid_relation_ends<Row>(registry, entry.from, entry.to);
    };
    std::vector<Entry> full_units;
    std::vector<Entry> delta_units;
    std::ranges::copy_if(full, std::back_inserter(full_units), of_units);
    std::ranges::copy_if(delta, std::back_inserter(delta_units), of_units);
    const auto same = [](const Entry& left, const Entry& right) {
        return left.from == right.from && left.to == right.to && same_kept_value(left.row, right.row);
    };
    const auto mismatch = std::ranges::mismatch(full_units, delta_units, same);
    if (mismatch.in1 != full_units.end()) {
        fail_keep_check(rule, keep_row_name(mismatch.in1->from, mismatch.in1->to), "differs after a delta run");
    }
    if (mismatch.in2 != delta_units.end()) {
        fail_keep_check(rule, keep_row_name(mismatch.in2->from, mismatch.in2->to), "is extra after a delta run");
    }
}

// The rows a delta run adds come in the order the full run adds them.
template <typename Store, typename Entry>
void check_new_row_order(const Store& store,
                         const std::vector<Entry>& full_new,
                         std::vector<Entry> added,
                         const std::unordered_set<KeepWitnesses::Key>& removed,
                         std::string_view rule) {
    std::erase_if(added, [&](const Entry& entry) {
        return store.find(entry.from, entry.to) != nullptr &&
               !removed.contains(KeepWitnesses::key(entry.from, entry.to));
    });
    const auto same_ends = [](const Entry& left, const Entry& right) {
        return left.from == right.from && left.to == right.to;
    };
    const auto mismatch = std::ranges::mismatch(full_new, added, same_ends);
    if (mismatch.in1 != full_new.end()) {
        fail_keep_check(rule, keep_row_name(mismatch.in1->from, mismatch.in1->to), "is added out of order by a delta run");
    }
    if (mismatch.in2 != added.end()) {
        fail_keep_check(rule, keep_row_name(mismatch.in2->from, mismatch.in2->to), "is added only by a delta run");
    }
}

// A row-domain keep's delta changes against its full run: the store after
// the changes holds the full run's rows, and new rows come in its order.
template <typename Entry>
void check_relation_changes(entt::registry& registry,
                            const std::vector<Entry>& full,
                            const KeepRowChanges<Entry>& changes,
                            std::string_view rule) {
    using Row         = decltype(Entry::row);
    const auto& store = relation_store<Row>(registry);
    const auto valid  = [&](const Entry& entry) { return valid_relation_ends<Row>(registry, entry.from, entry.to); };
    std::unordered_set<KeepWitnesses::Key> removed;
    for (const auto& [from, to] : changes.removed) {
        removed.insert(KeepWitnesses::key(from, to));
    }
    std::unordered_map<KeepWitnesses::Key, Row> predicted;
    for (const auto& entry : store.rows()) {
        if (!removed.contains(KeepWitnesses::key(entry.from, entry.to))) {
            predicted.emplace(KeepWitnesses::key(entry.from, entry.to), entry.row);
        }
    }
    std::vector<Entry> added;
    std::ranges::copy_if(changes.added, std::back_inserter(added), valid);
    for (const auto& entry : added) {
        predicted.insert_or_assign(KeepWitnesses::key(entry.from, entry.to), entry.row);
    }
    for (const auto& entry : changes.updated) {
        if (const auto found = predicted.find(KeepWitnesses::key(entry.from, entry.to)); found != predicted.end()) {
            found->second = entry.row;
        }
    }
    std::vector<Entry> full_new;
    std::unordered_set<KeepWitnesses::Key> selected;
    for (const auto& entry : full) {
        const auto key = KeepWitnesses::key(entry.from, entry.to);
        if (!valid(entry) || !selected.insert(key).second) {
            continue;
        }
        const auto found = predicted.find(key);
        if (found == predicted.end()) {
            fail_keep_check(rule, keep_row_name(entry.from, entry.to), "is missing after a delta run");
        }
        if (!same_kept_value(found->second, entry.row)) {
            fail_keep_check(rule, keep_row_name(entry.from, entry.to), "has other values after a delta run");
        }
        if (store.find(entry.from, entry.to) == nullptr || removed.contains(key)) {
            full_new.push_back(entry);
        }
    }
    for (const auto& [key, row] : predicted) {
        if (!selected.contains(key)) {
            const auto [from, to] = KeepWitnesses::ends(key);
            fail_keep_check(rule, keep_row_name(from, to), "is still kept after a delta run");
        }
    }
    check_new_row_order(store, full_new, std::move(added), removed, rule);
}


// ── Host-write check ───────────────────────────────────────────────────────
// A check build copies every tracked trait when an activation ends and compares
// the copies when the next one starts. Between the two only host code runs, so a
// changed field that no feed saw is a direct write nobody announced.

enum class HostCheckPoint : std::uint8_t { Start, End };

using HostWriteCheck = void (*)(entt::registry&, HostCheckPoint);

// The generated program's check, set when it connects its inputs in a check build.
[[nodiscard]] inline HostWriteCheck& host_write_check() noexcept {
    static HostWriteCheck check = nullptr;
    return check;
}

struct HostBoundaryDepth {
    std::size_t open = 0;
};

// A boundary opened inside another, such as a drain of persistence outcomes, is no
// host boundary: the outer one's copies are taken only at its end.
inline void check_host_writes(entt::registry& registry, HostCheckPoint point) {
    auto* check = host_write_check();
    if (check == nullptr || !incremental_check_active()) {
        return;
    }
    auto& depth = registry.ctx().emplace<HostBoundaryDepth>().open;
    if (point == HostCheckPoint::Start ? depth++ > 0 : --depth > 0) {
        return;
    }
    check(registry, point);
}

struct HostWriteReader {
    bool subscribed = false;
};

// At the start of an activation, the entities a feed saw written since the last
// end, sorted; nullopt at an end, and when the feeds cannot say which changed.
[[nodiscard]] inline std::optional<std::vector<entt::entity>> host_writes_seen(entt::registry& registry,
                                                                               ChangeFeeds& feeds,
                                                                               std::span<const std::uint32_t> slots,
                                                                               HostCheckPoint point) {
    auto& state       = registry.ctx().emplace<HostWriteReader>();
    const auto reader = feeds.reader_of(&state);
    if (!state.subscribed) {
        for (const auto slot : slots) {
            feeds.read(slot, reader);
        }
        feeds.check_reader(reader);
        state.subscribed = true;
    }
    auto changes = feeds.take(reader);
    if (point == HostCheckPoint::End || changes.all) {
        return std::nullopt;
    }
    std::ranges::sort(changes.entities);
    return std::move(changes.entities);
}

// A copy holds the same value, so NaN equals NaN here.
template <typename Value>
[[nodiscard]] bool same_host_value(const Value& before, const Value& after) {
    if constexpr (std::is_floating_point_v<Value>) {
        return before == after || (std::isnan(before) && std::isnan(after));
    } else {
        return same_kept_value(before, after);
    }
}

template <typename Trait>
struct HostWriteShadow {
    std::vector<std::pair<entt::entity, Trait>> copies;
};

template <typename Trait>
void copy_host_shadow(entt::registry& registry) {
    auto& shadow = registry.ctx().emplace<HostWriteShadow<Trait>>();
    shadow.copies.clear();
    for (const auto [entity, value] : registry.view<Trait>().each()) {
        shadow.copies.emplace_back(entity, value);
    }
}

// Differs(const Trait& before, const Trait& after) -> the first changed field's name, or nullptr.
template <typename Trait, typename Differs>
void compare_host_shadow(const entt::registry& registry,
                         const std::vector<entt::entity>& seen,
                         std::string_view trait,
                         const Differs& differs) {
    const auto* shadow = registry.ctx().find<HostWriteShadow<Trait>>();
    if (shadow == nullptr) {
        return;
    }
    for (const auto& [entity, before] : shadow->copies) {
        if (!registry.valid(entity) || std::ranges::binary_search(seen, entity)) {
            continue;
        }
        const auto* now = registry.try_get<Trait>(entity);
        if (now == nullptr) {
            continue;
        }
        if (const char* field = differs(before, *now); field != nullptr) {
            fail_incremental_check("host write", std::string(trait) + "." + field + " of entity " +
                                                     keep_row_name(entity) + " changed with no announced write");
        }
    }
}

}  // namespace cactus::runtime::entt_backend
