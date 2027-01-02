#pragma once

#include "backends/cpp-entt/change_feeds.hpp"
#include "backends/cpp-entt/creation_order.hpp"
#include "backends/cpp-entt/perf_counters.hpp"

#include <entt/entt.hpp>
#include <raylib.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace cactus::runtime::entt_backend {

// ── Persistent pair-binding indexes ──────────────────────────────────────────
// A pair pass that reduces per one binding can look up the other binding's
// candidates in an index kept across passes, instead of snapshotting every
// member each pass. An index reads the change feeds of the traits that decide
// its members and their keys or bounds; generated code reclassifies each
// changed entity before the pass reads the index. Candidates come back in
// creation order, so folds see their rows in the same order as a full scan.

using OrderedEntity = std::pair<std::uint64_t, entt::entity>;

// Closed-interval overlap of two bounds, the same test the sweep-and-prune
// broad phase uses.
[[nodiscard]] inline bool proxy_bounds_overlap(Vector3 a_min, Vector3 a_max, Vector3 b_min, Vector3 b_max) noexcept {
    return a_max.x >= b_min.x && b_max.x >= a_min.x && a_max.y >= b_min.y && b_max.y >= a_min.y &&
           a_max.z >= b_min.z && b_max.z >= a_min.z;
}

// In a check build: an index of `size` entities holds every member and nothing else.
// Held(entity) -> nullopt for a non-member, else whether the index holds it as it is now.
template <typename Held>
void check_index_members(const entt::registry& registry,
                         std::string_view index,
                         std::string_view missing,
                         std::size_t size,
                         const Held& held) {
    if (!incremental_check_active()) {
        return;
    }
    std::size_t members = 0;
    for (const auto entity : registry.view<entt::entity>()) {
        const std::optional<bool> found = held(entity);
        if (!found.has_value()) {
            continue;
        }
        ++members;
        if (!*found) {
            fail_incremental_check(index, "member " + keep_row_name(entity) + " " + std::string(missing));
        }
    }
    if (members != size) {
        fail_incremental_check(index, "holds entities that are no longer members");
    }
}

// The world something was built for.
struct WorldStamp {
    const entt::registry* registry = nullptr;
    std::uint64_t world            = 0;

    [[nodiscard]] bool stale(const entt::registry& current) const noexcept {
        return registry != &current || world != world_of(current);
    }
    void stamp(const entt::registry& current) noexcept {
        registry = &current;
        world    = world_of(current);
    }
};

// The entities whose membership, key or bounds may have changed since an index
// last caught up: a reader of the feeds of the traits that decide them.
class BindingIndexTracker {
public:
    // Takes the changes of Traits' entities in `registry` since the last call; `domain`
    // bounds how many it holds. True when the index must rebuild from every member:
    // it was built for another world, or more changed than its reader holds.
    template <typename... Traits>
    [[nodiscard]] bool follow(entt::registry& registry, std::size_t domain) {
        auto& feeds       = change_feeds(registry);
        const auto reader = feeds.reader_of(this);
        if (built_.stale(registry)) {
            (feeds.read(follow_trait<Traits>(registry, feeds), reader), ...);
            (void)feeds.take(reader);
            built_.stamp(registry);
            pending_.clear();
            count_index_rebuild();
            return true;
        }
        feeds.limit(reader, domain);
        auto changes = feeds.take(reader);
        if (changes.all) {
            pending_.clear();
            count_index_rebuild();
            return true;
        }
        if (pending_.empty()) {
            pending_.swap(changes.entities);
        } else {
            pending_.insert(pending_.end(), changes.entities.begin(), changes.entities.end());
        }
        return false;
    }

    void reset() noexcept { pending_.clear(); }

    void mark(entt::entity entity) { pending_.push_back(entity); }

    // The marked entities, each once, and forgets them. Valid until the next take.
    [[nodiscard]] const std::vector<entt::entity>& take_pending() {
        taken_.swap(pending_);
        pending_.clear();
        std::ranges::sort(taken_);
        const auto [first, last] = std::ranges::unique(taken_);
        taken_.erase(first, last);
        return taken_;
    }

    // Ends a catch-up: invalidates the taken entities and frees the buffer of a
    // large one, such as a world's first build.
    void settle() {
        if (taken_.capacity() > kKeptBuffer) {
            taken_ = std::vector<entt::entity>{};
        }
        taken_.clear();
    }

private:
    static constexpr std::size_t kKeptBuffer = 1024;

    WorldStamp built_;
    std::vector<entt::entity> pending_;
    std::vector<entt::entity> taken_;
};

// One index per Key: passes whose generated index code is identical share it,
// so each catches up once and keeps one copy of the members.
template <typename Index, std::uint64_t Key>
[[nodiscard]] Index& shared_binding_index() {
    static Index index;
    return index;
}

// The entities carrying every trait in Required and none in Excluded, oldest
// first, kept across passes. Construction or destruction of any of those
// traits marks it stale, as does a new world, and the next read sorts again.
// Structural changes apply only at commit, so a membership never changes while
// a pass iterates it.
template <typename Exclusion, typename... Required>
class FilteredMembership;

template <typename... Excluded, typename... Required>
class FilteredMembership<entt::exclude_t<Excluded...>, Required...> {
public:
    [[nodiscard]] const std::vector<entt::entity>& members(entt::registry& registry) {
        if (built_.stale(registry)) {
            built_.stamp(registry);
            watch<Required...>(registry);
            watch<Excluded...>(registry);
            dirty_ = true;
        }
        if (dirty_) {
            order_by_creation(registry, registry.view<Required...>(entt::exclude<Excluded...>), members_);
            dirty_   = false;
            ++builds_;
        }
        return members_;
    }

    // How many times the members were sorted.
    [[nodiscard]] std::size_t builds() const noexcept {
        return builds_;
    }

    // An entity lacking a required trait is outside the membership both before and after the change.
    void on_signal(entt::registry& registry, entt::entity entity) noexcept {
        if (&registry == built_.registry && registry.all_of<Required...>(entity)) {
            dirty_ = true;
        }
    }

private:
    template <typename... Traits>
    void watch(entt::registry& registry) {
        (
            [&] {
                registry.on_construct<Traits>().disconnect(this);
                registry.on_destroy<Traits>().disconnect(this);
                registry.on_construct<Traits>().template connect<&FilteredMembership::on_signal>(*this);
                registry.on_destroy<Traits>().template connect<&FilteredMembership::on_signal>(*this);
            }(),
            ...);
    }

    WorldStamp built_;
    std::vector<entt::entity> members_;
    std::size_t builds_ = 0;
    bool dirty_         = true;
};

template <typename... Required>
using OrderedMembership = FilteredMembership<entt::exclude_t<>, Required...>;

template <typename Exclusion, typename... Required>
[[nodiscard]] FilteredMembership<Exclusion, Required...>& shared_filtered_membership() {
    static FilteredMembership<Exclusion, Required...> membership;
    return membership;
}

template <typename... Required>
[[nodiscard]] OrderedMembership<Required...>& shared_ordered_membership() {
    return shared_filtered_membership<entt::exclude_t<>, Required...>();
}

template <typename... Required, typename... Excluded>
[[nodiscard]] const std::vector<entt::entity>& ordered_membership(
    entt::registry& registry, entt::exclude_t<Excluded...> /*excluded*/ = entt::exclude_t<Excluded...>{}) {
    return shared_filtered_membership<entt::exclude_t<Excluded...>, Required...>().members(registry);
}

// A paged map from an entity's index to a uint32 value, with pages made on
// demand, as in EnTT's sparse sets. Versions are not compared: callers check
// the handle they stored.
class SparseSlots {
public:
    static constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

    [[nodiscard]] std::uint32_t get(entt::entity entity) const noexcept {
        const auto index = page_index(entity);
        const auto page  = index / kPageSize;
        return page < pages_.size() && pages_[page] != nullptr ? (*pages_[page])[index % kPageSize] : kNone;
    }

    void set(entt::entity entity, std::uint32_t value) {
        const auto index = page_index(entity);
        const auto page  = index / kPageSize;
        if (page >= pages_.size()) {
            pages_.resize(page + 1);
        }
        if (pages_[page] == nullptr) {
            pages_[page] = std::make_unique_for_overwrite<Page>();
            pages_[page]->fill(kNone);
            ++page_count_;
        }
        (*pages_[page])[index % kPageSize] = value;
    }

    void erase(entt::entity entity) noexcept {
        const auto index = page_index(entity);
        const auto page  = index / kPageSize;
        if (page < pages_.size() && pages_[page] != nullptr) {
            (*pages_[page])[index % kPageSize] = kNone;
        }
    }

    void clear() noexcept {
        pages_.clear();
        page_count_ = 0;
    }

    [[nodiscard]] std::size_t page_count() const noexcept { return page_count_; }

private:
    static constexpr std::size_t kPageSize = 1024;
    using Page                             = std::array<std::uint32_t, kPageSize>;

    [[nodiscard]] static std::size_t page_index(entt::entity entity) noexcept {
        return static_cast<std::size_t>(entt::to_entity(entity));
    }

    std::vector<std::unique_ptr<Page>> pages_;
    std::size_t page_count_ = 0;
};

// Chains store full handles as uint32; the null handle doubles as the end mark.
static_assert(entt::to_integral(entt::entity{entt::null}) == SparseSlots::kNone);

[[nodiscard]] inline std::uint32_t entity_bits(entt::entity entity) noexcept {
    return static_cast<std::uint32_t>(entt::to_integral(entity));
}
[[nodiscard]] inline entt::entity entity_from_bits(std::uint32_t bits) noexcept {
    return entt::entity{bits};
}

// Static members' 3D bounds in CSR buckets over hashed cubic cells, shared by up to 32 owners.
class StaticGrid3D {
public:
    static constexpr float kMinGridCellSize = 1e-3F;
    // Room for rounding and proxy skin on members of the requested size.
    static constexpr float kCellSlack = 1.0625F;
    static constexpr std::uint32_t kAllOwners = std::numeric_limits<std::uint32_t>::max();
    static constexpr std::size_t kMaxOwners   = 32;

    [[nodiscard]] static constexpr std::uint32_t owner_mask(std::size_t owner) noexcept {
        return std::uint32_t{1} << owner;
    }

    // A non-positive or non-finite size is chosen at the first merge from the members' median extent.
    void clear(float cell_size);
    // Whether `owner` did not hold the member before. Bounds that differ from
    // the stored ones refile the member for every owner.
    bool insert(entt::entity entity, Vector3 min, Vector3 max, std::size_t owner = 0);
    // Whether `owner` held the member.
    bool remove(entt::entity entity, std::size_t owner = 0);
    // Drops every member `owner` holds.
    void release(std::size_t owner);
    // Whether `owner` holds the member with these bounds.
    [[nodiscard]] bool holds(entt::entity entity, std::size_t owner, Vector3 min, Vector3 max) const noexcept;
    // Appends every member held by one of `owners` whose bounds overlap
    // [min, max], in no order and possibly more than once.
    void query(Vector3 min, Vector3 max, std::vector<entt::entity>& out, std::uint32_t owners = kAllOwners);
    // Lets concurrent queries only read until the next insert.
    void settle() {
        if (merge_due()) {
            merge();
        }
    }
    [[nodiscard]] bool contains(entt::entity entity) const noexcept { return find(entity) != SparseSlots::kNone; }
    [[nodiscard]] std::size_t size() const noexcept { return live_; }
    [[nodiscard]] float cell_size() const noexcept { return cell_size_; }

private:
    struct Member {
        entt::entity entity{entt::null};
        std::uint32_t owners = 0;
        Vector3 min{};
        Vector3 max{};
    };

    [[nodiscard]] std::uint32_t find(entt::entity entity) const noexcept;
    void file_slot(std::uint32_t slot);
    void drop(std::uint32_t slot);
    void set_cell_size(float cell_size) noexcept;
    [[nodiscard]] bool merge_due() const noexcept;
    void merge();
    void choose_cell_size();
    void scan_cells(Vector3 min, Vector3 max, std::uint32_t owners, std::vector<entt::entity>& out) const;
    [[nodiscard]] std::size_t bucket_of(std::int64_t x, std::int64_t y, std::int64_t z) const noexcept;
    // Visits each cell `member` is filed in; false when it is kept aside.
    template <typename Visit>
    bool for_each_filing(const Member& member, const Visit& visit) const;

    float cell_size_     = 1.0F;
    double inverse_cell_ = 1.0;
    bool size_pending_   = false;
    std::vector<Member> members_;  // [0, merged_) are filed; the rest wait in the side list
    std::size_t merged_ = 0;
    std::size_t live_   = 0;
    std::size_t dead_   = 0;
    SparseSlots slots_;
    std::vector<std::uint32_t> conflicts_;  // live members whose entity index slots_ gives another version
    std::vector<std::uint32_t> offsets_;    // per bucket, its first filing; one extra end mark
    std::vector<std::uint32_t> filed_;      // member slots, by bucket
    std::vector<std::uint32_t> aside_;
};

// A static grid that spatial indexes with the same bounds code share. It is
// cleared once per world; an index joins once per world as a new owner, and
// one that resets again in the same world drops what it held.
class StaticStore3D {
public:
    // The owner number of the joining index; `joined` is the index's stamp of its last join.
    std::size_t join(const entt::registry& registry, float cell_size, WorldStamp& joined, std::size_t owner) {
        if (built_.stale(registry)) {
            built_.stamp(registry);
            grid_.clear(cell_size);
            owners_ = 0;
        }
        if (!joined.stale(registry)) {
            grid_.release(owner);
            return owner;
        }
        joined.stamp(registry);
        return std::min(owners_++, StaticGrid3D::kMaxOwners - 1);
    }

    [[nodiscard]] StaticGrid3D& grid() noexcept { return grid_; }

private:
    WorldStamp built_;
    std::size_t owners_ = 0;
    StaticGrid3D grid_;
};

// Largest extents of collider shapes, and the median a grid cell size is taken from.
[[nodiscard]] constexpr float box_extent(Vector3 size) noexcept {
    return std::max({size.x, size.y, size.z});
}
[[nodiscard]] constexpr float sphere_extent(float radius) noexcept {
    return 2.0F * radius;
}
[[nodiscard]] constexpr float capsule_extent(float radius, float height) noexcept {
    return std::max(2.0F * radius, height);
}
template <std::size_t N>
[[nodiscard]] constexpr float median_extent(std::array<float, N> extents) noexcept {
    std::ranges::sort(extents);
    return extents[N / 2];
}

template <std::uint64_t Key>
[[nodiscard]] StaticStore3D& shared_static_store() {
    static StaticStore3D store;
    return store;
}

// One pair binding's members, split by whether their bounds can change: static
// members live in a shared grid; dynamic members are listed in creation order
// and their bounds recomputed by each pass.
class SpatialBindingIndex3D {
public:
    [[nodiscard]] BindingIndexTracker& tracker() noexcept { return tracker_; }

    // A member's bounds, or nullopt for an entity that is no member or has no
    // bounds (it can only miss).
    struct Classified {
        bool member    = false;
        bool is_static = false;
        std::optional<std::pair<Vector3, Vector3>> bounds;
    };

    void reset(const entt::registry& registry, StaticStore3D& store, float cell_size) {
        tracker_.reset();
        owner_        = store.join(registry, cell_size, joined_, owner_);
        grid_         = &store.grid();
        static_count_ = 0;
        dynamic_.clear();
    }

    // Reclassifies every marked entity. Classify(entt::entity) -> Classified.
    template <typename Classify>
    void catch_up(const entt::registry& registry, const Classify& classify) {
        for (const auto entity : tracker_.take_pending()) {
            if (grid_->remove(entity, owner_)) {
                --static_count_;
            }
            std::erase_if(dynamic_, [&](const OrderedEntity& member) { return member.second == entity; });
            if (!registry.valid(entity)) {
                continue;
            }
            const Classified found = classify(entity);
            if (!found.member) {
                continue;
            }
            const auto ordinal = creation_ordinal(registry, entity);
            if (!found.is_static) {
                dynamic_.insert(std::ranges::upper_bound(dynamic_, OrderedEntity{ordinal, entity}),
                                OrderedEntity{ordinal, entity});
                continue;
            }
            if (found.bounds.has_value() && grid_->insert(entity, found.bounds->first, found.bounds->second, owner_)) {
                ++static_count_;
            }
        }
        tracker_.settle();
        check_members(registry, classify);
    }

    using Bounds        = std::pair<Vector3, Vector3>;
    using BoundedMember = std::pair<OrderedEntity, Bounds>;

    void settle() { grid_->settle(); }

    // Appends the static members whose bounds overlap [min, max], each once, oldest first.
    void query_static(const entt::registry& registry, Vector3 min, Vector3 max, std::vector<OrderedEntity>& out) {
        // Per thread: handlers of a parallel batch may query one shared index at once.
        thread_local std::vector<entt::entity> found;
        found.clear();
        grid_->query(min, max, found, StaticGrid3D::owner_mask(owner_));
        std::ranges::sort(found);
        const auto duplicates = std::ranges::unique(found).begin();
        const auto first      = std::ssize(out);
        for (auto entity = found.begin(); entity != duplicates; ++entity) {
            out.emplace_back(creation_ordinal(registry, *entity), *entity);
        }
        std::sort(out.begin() + first, out.end());
        if (found.capacity() > kKeptScratch) {
            found = std::vector<entt::entity>{};
        }
    }

    // Replaces `out` with the dynamic members and their bounds this pass,
    // oldest first. BoundsOf(entt::entity) -> std::optional<Bounds>; a member
    // without bounds is left out.
    template <typename BoundsOf>
    void bound_dynamic(const BoundsOf& bounds_of, std::vector<BoundedMember>& out) const {
        out.clear();
        for (const auto& member : dynamic_) {
            if (const std::optional<Bounds> bounds = bounds_of(member.second); bounds.has_value()) {
                out.emplace_back(member, *bounds);
            }
        }
    }

    // Replaces `out` with the members whose bounds overlap [min, max], oldest
    // first: static members from the grid and `dynamic` from bound_dynamic().
    void candidates(const entt::registry& registry,
                    Vector3 min,
                    Vector3 max,
                    const std::vector<BoundedMember>& dynamic,
                    std::vector<OrderedEntity>& out) {
        out.clear();
        query_static(registry, min, max, out);
        const auto static_count = std::ssize(out);
        for (const auto& [member, bounds] : dynamic) {
            if (proxy_bounds_overlap(min, max, bounds.first, bounds.second)) {
                out.push_back(member);
            }
        }
        std::ranges::inplace_merge(out, out.begin() + static_count);
    }

    // Dynamic members, oldest first.
    [[nodiscard]] const std::vector<OrderedEntity>& dynamic_members() const noexcept { return dynamic_; }
    [[nodiscard]] std::size_t static_size() const noexcept { return static_count_; }

    // In a check build: the index holds exactly what a rebuild from every member would.
    template <typename Classify>
    void check_members(const entt::registry& registry, const Classify& classify) const {
        check_index_members(registry, "spatial index", "is missing or stale", static_count_ + dynamic_.size(),
                            [&](entt::entity entity) -> std::optional<bool> {
                                const Classified found = classify(entity);
                                if (!found.member || (found.is_static && !found.bounds.has_value())) {
                                    return std::nullopt;
                                }
                                return found.is_static ? grid_->holds(entity, owner_, found.bounds->first,
                                                                      found.bounds->second)
                                                       : std::ranges::contains(dynamic_, entity,
                                                                               &OrderedEntity::second);
                            });
    }

private:
    static constexpr std::size_t kKeptScratch = 4096;

    BindingIndexTracker tracker_;
    StaticGrid3D* grid_       = nullptr;
    WorldStamp joined_;
    std::size_t owner_        = 0;
    std::size_t static_count_ = 0;
    std::vector<OrderedEntity> dynamic_;
};

template <typename Key>
struct JoiningMember {
    Key key;
    std::uint64_t ordinal = 0;
    entt::entity entity{entt::null};
};

// Forgets every marked entity, then files those that are still members, one key at a time,
// oldest first, so a chain only ever reads the ordinals of live members.
// Drop(pending); KeyOf(entt::entity) -> std::optional<Key>; Place(key, members of that key).
template <typename Drop, typename KeyOf, typename Place>
void catch_up_by_key(BindingIndexTracker& tracker,
                     const entt::registry& registry,
                     const Drop& drop,
                     const KeyOf& key_of,
                     const Place& place) {
    using Key           = std::invoke_result_t<KeyOf, entt::entity>::value_type;
    using Joining       = JoiningMember<Key>;
    const auto& pending = tracker.take_pending();
    drop(pending);
    std::vector<Joining> joining;
    joining.reserve(pending.size());
    for (const auto entity : pending) {
        if (!registry.valid(entity)) {
            continue;
        }
        if (std::optional<Key> key = key_of(entity); key.has_value()) {
            joining.push_back({.key = *key, .ordinal = creation_ordinal(registry, entity), .entity = entity});
        }
    }
    tracker.settle();
    std::ranges::sort(joining, {}, [](const Joining& member) { return std::tie(member.key, member.ordinal); });
    const auto same_key = [](const Joining& left, const Joining& right) { return left.key == right.key; };
    for (const auto group : joining | std::views::chunk_by(same_key)) {
        place(group.front().key, std::span<const Joining>{group});
    }
}

// In a check build: `index` holds exactly the members `key_of` names, each under its key.
template <typename Index, typename KeyOf>
void check_key_index(const Index& index, const entt::registry& registry, const KeyOf& key_of) {
    std::vector<entt::entity> found;
    check_index_members(registry, "equality index", "is missing under its key", index.size(),
                        [&](entt::entity entity) -> std::optional<bool> {
                            const auto key = key_of(entity);
                            if (!key.has_value()) {
                                return std::nullopt;
                            }
                            index.find(registry, *key, found);
                            return std::ranges::contains(found, entity);
                        });
}

// Splices `joining`, oldest first, into an oldest-first chain in one walk.
// NextOf(bits) -> bits; SetNext(bits, bits).
template <typename Key, typename NextOf, typename SetNext>
void chain_merge(const entt::registry& registry,
                 std::uint32_t& head,
                 std::span<const JoiningMember<Key>> joining,
                 const NextOf& next_of,
                 const SetNext& set_next) {
    auto previous      = SparseSlots::kNone;
    auto current       = head;
    std::size_t visits = 0;
    for (const auto& member : joining) {
        while (current != SparseSlots::kNone &&
               creation_ordinal(registry, entity_from_bits(current)) < member.ordinal) {
            previous = current;
            current  = next_of(current);
            ++visits;
        }
        const auto bits = entity_bits(member.entity);
        if (previous == SparseSlots::kNone) {
            head = bits;
        } else {
            set_next(previous, bits);
        }
        set_next(bits, current);
        previous = bits;
    }
    count_index_visits(visits);
}

// Unlinks the `count` members of a chain that `leaving(bits)` names, in one walk.
template <typename Leaving, typename NextOf, typename SetNext>
void chain_drop(std::uint32_t& head,
                std::size_t count,
                const Leaving& leaving,
                const NextOf& next_of,
                const SetNext& set_next) {
    auto previous      = SparseSlots::kNone;
    auto current       = head;
    std::size_t visits = 0;
    while (count != 0 && current != SparseSlots::kNone) {
        const auto after = next_of(current);
        ++visits;
        if (!leaving(current)) {
            previous = current;
        } else {
            --count;
            if (previous == SparseSlots::kNone) {
                head = after;
            } else {
                set_next(previous, after);
            }
        }
        current = after;
    }
    count_index_visits(visits);
}

// Sorts `groups` and calls `visit(group, count)` once for each distinct one.
template <typename Visit>
void for_each_group(std::vector<std::uint32_t>& groups, const Visit& visit) {
    std::ranges::sort(groups);
    for (const auto group : groups | std::views::chunk_by(std::ranges::equal_to{})) {
        visit(group.front(), static_cast<std::size_t>(group.size()));
    }
}

// An equality index over keys whose parts all have known ranges: one row per
// value combination in a block per container entity. Members that cannot be
// addressed wait in an overflow list every query scans.
template <std::size_t Parts>
class DenseKeyIndex {
public:
    // [lo, hi) per part.
    using Extents = std::array<std::pair<std::int64_t, std::int64_t>, Parts>;
    struct Key {
        entt::entity block{entt::null};
        std::array<std::int64_t, Parts> values{};

        friend auto operator<=>(const Key&, const Key&) = default;
    };

    [[nodiscard]] BindingIndexTracker& tracker() noexcept { return tracker_; }

    void reset(const entt::registry& /*registry*/) {
        tracker_.reset();
        rows_.clear();
        next_.clear();
        block_of_.clear();
        blocks_.clear();
        heads_.clear();
        overflow_.clear();
        unblocked_ = kNone;
        size_      = 0;
    }

    // KeyOf(entt::entity) -> std::optional<Key>, nullopt for a non-member.
    // ExtentsOf(entt::entity block) -> std::optional<Extents>, read when a
    // block gets its first member.
    template <typename KeyOf, typename ExtentsOf>
    void catch_up(const entt::registry& registry, const KeyOf& key_of, const ExtentsOf& extents_of) {
        catch_up_by_key(
            tracker_, registry, [&](const std::vector<entt::entity>& pending) { drop(pending); }, key_of,
            [&](const Key& key, std::span<const JoiningMember<Key>> members) {
                place(registry, key, members, extents_of);
            });
        check_key_index(*this, registry, key_of);
    }

    // Replaces `out` with the members whose key equals `key`, oldest first.
    void find(const entt::registry& registry, const Key& key, std::vector<entt::entity>& out) const {
        const auto block = key.block == entt::null ? unblocked_ : find_block(key.block);
        gather(registry, key.values, block == kNone ? std::span<const Block>{} : std::span{&blocks_[block], 1},
               [&](const Key& waiting) { return waiting.block == key.block; }, out);
    }

    // Replaces `out` with the members of any block whose values equal
    // `values`, oldest first.
    void find_any_block(const entt::registry& registry,
                        const std::array<std::int64_t, Parts>& values,
                        std::vector<entt::entity>& out) const {
        gather(registry, values, blocks_, [](const Key&) { return true; }, out);
    }

    // Replaces `out` with the members of any block whose every value lies in
    // [lo, hi], both inclusive, oldest first.
    void find_region(const entt::registry& registry,
                     const std::array<std::int64_t, Parts>& lo,
                     const std::array<std::int64_t, Parts>& hi,
                     std::vector<entt::entity>& out) const {
        out.clear();
        for (const auto& block : blocks_) {
            std::array<std::int64_t, Parts> from{};
            std::array<std::int64_t, Parts> to{};
            bool empty = false;
            for (std::size_t part = 0; part < Parts; ++part) {
                from[part] = std::max(lo[part], block.extents[part].first);
                to[part]   = std::min(hi[part], block.extents[part].second - 1);
                empty      = empty || from[part] > to[part];
            }
            if (empty) {
                continue;
            }
            for (auto values = from;;) {
                for (auto member = heads_[row_in(block, values)]; member != kNone;
                     member      = next_.get(entity_from_bits(member))) {
                    out.push_back(entity_from_bits(member));
                }
                std::size_t part = Parts;
                while (part > 0 && ++values[part - 1] > to[part - 1]) {
                    values[part - 1] = from[part - 1];
                    --part;
                }
                if (part == 0) {
                    break;
                }
            }
        }
        for (const auto& member : overflow_) {
            bool inside = true;
            for (std::size_t part = 0; part < Parts; ++part) {
                inside = inside && member.key.values[part] >= lo[part] && member.key.values[part] <= hi[part];
            }
            if (inside) {
                out.push_back(member.entity);
            }
        }
        std::ranges::sort(out, {}, [&](entt::entity entity) { return creation_ordinal(registry, entity); });
    }

    [[nodiscard]] std::size_t size() const noexcept { return size_; }

private:
    static constexpr std::uint32_t kNone     = SparseSlots::kNone;
    static constexpr std::uint32_t kOverflow = kNone - 1;
    // A block needing more rows than this is not addressed; its members wait in the overflow list.
    static constexpr std::uint64_t kMaxBlockRows = std::uint64_t{1} << 24U;

    struct Block {
        entt::entity handle{entt::null};
        std::uint32_t base = 0;
        std::uint32_t rows = 0;
        Extents extents{};
    };
    using Waiting = JoiningMember<Key>;

    [[nodiscard]] static std::uint32_t row_in(const Block& block, const std::array<std::int64_t, Parts>& values) noexcept {
        std::uint64_t offset = 0;
        for (std::size_t part = 0; part < Parts; ++part) {
            const auto [lo, hi] = block.extents[part];
            if (values[part] < lo || values[part] >= hi) {
                return kNone;
            }
            offset = (offset * static_cast<std::uint64_t>(hi - lo)) + static_cast<std::uint64_t>(values[part] - lo);
        }
        return block.base + static_cast<std::uint32_t>(offset);
    }

    // Rows for these extents, or nullopt when they are too many to address.
    [[nodiscard]] static std::optional<std::uint32_t> row_count(const Extents& extents) noexcept {
        std::uint64_t rows = 1;
        for (const auto& [lo, hi] : extents) {
            const auto span = hi > lo ? static_cast<std::uint64_t>(hi - lo) : 0U;
            if (span != 0 && rows > kMaxBlockRows / span) {
                return std::nullopt;
            }
            rows *= span;
        }
        return static_cast<std::uint32_t>(rows);
    }

    template <typename BlockMatches>
    void gather(const entt::registry& registry,
                const std::array<std::int64_t, Parts>& values,
                std::span<const Block> blocks,
                const BlockMatches& block_matches,
                std::vector<entt::entity>& out) const {
        out.clear();
        std::size_t sources = 0;
        for (const auto& block : blocks) {
            const auto row = row_in(block, values);
            if (row == kNone || heads_[row] == kNone) {
                continue;
            }
            ++sources;
            for (auto member = heads_[row]; member != kNone; member = next_.get(entity_from_bits(member))) {
                out.push_back(entity_from_bits(member));
            }
        }
        const auto chained = out.size();
        for (const auto& member : overflow_) {
            if (member.key.values == values && block_matches(member.key)) {
                out.push_back(member.entity);
            }
        }
        sources += out.size() > chained ? 1U : 0U;
        if (sources > 1) {
            std::ranges::sort(out, {}, [&](entt::entity entity) { return creation_ordinal(registry, entity); });
        }
    }

    [[nodiscard]] std::uint32_t find_block(entt::entity handle) const noexcept {
        const auto block = block_of_.get(handle);
        return block != kNone && blocks_[block].handle == handle ? block : kNone;
    }

    [[nodiscard]] bool region_empty(const Block& block) const noexcept {
        return std::all_of(heads_.begin() + block.base, heads_.begin() + block.base + block.rows,
                           [](std::uint32_t head) { return head == kNone; });
    }

    // Sizes `block` for `handle`, reusing its rows when they are enough.
    template <typename ExtentsOf>
    [[nodiscard]] bool size_block(Block& block, entt::entity handle, const ExtentsOf& extents_of, bool reuse) {
        const std::optional<Extents> extents = extents_of(handle);
        const auto rows = extents.has_value() ? row_count(*extents) : std::nullopt;
        if (!rows.has_value()) {
            return false;
        }
        if (!reuse || *rows > block.rows) {
            if (heads_.size() + *rows >= kOverflow) {
                return false;
            }
            block.base = static_cast<std::uint32_t>(heads_.size());
            heads_.resize(heads_.size() + *rows, kNone);
        }
        block.handle  = handle;
        block.rows    = *rows;
        block.extents = *extents;
        return true;
    }

    // The block of `handle`, made on first use; kNone when it cannot be addressed.
    template <typename ExtentsOf>
    [[nodiscard]] std::uint32_t block_for(entt::entity handle, const ExtentsOf& extents_of) {
        auto known = handle == entt::null ? unblocked_ : block_of_.get(handle);
        if (known != kNone) {
            auto& block = blocks_[known];
            if (block.handle == handle) {
                return known;
            }
            // Another version of this entity index owns the block; reuse it once it is empty.
            if (!region_empty(block) || !size_block(block, handle, extents_of, true)) {
                return kNone;
            }
            return known;
        }
        Block block;
        if (!size_block(block, handle, extents_of, false)) {
            return kNone;
        }
        known = static_cast<std::uint32_t>(blocks_.size());
        blocks_.push_back(block);
        if (handle == entt::null) {
            unblocked_ = known;
        } else {
            block_of_.set(handle, known);
        }
        return known;
    }

    template <typename ExtentsOf>
    void place(const entt::registry& registry,
               const Key& key,
               std::span<const JoiningMember<Key>> members,
               const ExtentsOf& extents_of) {
        size_ += members.size();
        const auto block = block_for(key.block, extents_of);
        const auto row   = block == kNone ? kNone : row_in(blocks_[block], key.values);
        for (const auto& member : members) {
            rows_.set(member.entity, row == kNone ? kOverflow : row);
        }
        if (row == kNone) {
            wait(members);
        } else {
            chain_merge(registry, heads_[row], members, next_of(), set_next());
        }
    }

    void wait(std::span<const JoiningMember<Key>> members) {
        const auto waiting = static_cast<std::ptrdiff_t>(overflow_.size());
        count_index_visits(overflow_.size());
        overflow_.insert(overflow_.end(), members.begin(), members.end());
        std::ranges::inplace_merge(overflow_, overflow_.begin() + waiting, {}, &Waiting::ordinal);
    }

    [[nodiscard]] auto next_of() const noexcept {
        return [this](std::uint32_t member) { return next_.get(entity_from_bits(member)); };
    }
    [[nodiscard]] auto set_next() noexcept {
        return [this](std::uint32_t member, std::uint32_t next) { next_.set(entity_from_bits(member), next); };
    }

    void drop(const std::vector<entt::entity>& pending) {
        std::vector<std::uint32_t> rows;
        for (const auto entity : pending) {
            if (const auto row = rows_.get(entity); row != kNone) {
                rows.push_back(row);
                rows_.erase(entity);
            }
        }
        size_ -= rows.size();
        for_each_group(rows, [&](std::uint32_t row, std::size_t count) {
            if (row == kOverflow) {
                count_index_visits(overflow_.size());
                std::erase_if(overflow_, [&](const Waiting& waiting) { return rows_.get(waiting.entity) == kNone; });
                return;
            }
            chain_drop(heads_[row], count,
                       [&](std::uint32_t member) { return rows_.get(entity_from_bits(member)) == kNone; }, next_of(),
                       set_next());
        });
    }

    BindingIndexTracker tracker_;
    SparseSlots rows_;
    SparseSlots next_;
    SparseSlots block_of_;
    std::vector<Block> blocks_;
    std::vector<std::uint32_t> heads_;
    std::vector<Waiting> overflow_;
    std::uint32_t unblocked_ = kNone;
    std::size_t size_        = 0;
};

template <std::size_t K>
[[nodiscard]] std::size_t equality_key_hash(const std::array<std::uint64_t, K>& key) noexcept {
    std::uint64_t value = 1469598103934665603ULL;
    for (const auto part : key) {
        value = (value ^ part) * 1099511628211ULL;
        value ^= value >> 29U;
    }
    return static_cast<std::size_t>(value);
}

// An equality index over keys with a part no range bounds: an open-addressing
// table from key to its oldest member, the rest chained oldest first.
template <std::size_t K>
class FlatKeyIndex {
public:
    using Key = std::array<std::uint64_t, K>;

    [[nodiscard]] BindingIndexTracker& tracker() noexcept { return tracker_; }

    void reset(const entt::registry& /*registry*/) {
        tracker_.reset();
        table_.clear();
        members_.clear();
        slot_of_.clear();
        used_ = 0;
        keys_ = 0;
    }

    // KeyOf(entt::entity) -> std::optional<Key>, nullopt for a non-member.
    template <typename KeyOf>
    void catch_up(const entt::registry& registry, const KeyOf& key_of) {
        catch_up_by_key(
            tracker_, registry, [&](const std::vector<entt::entity>& pending) { drop(pending); }, key_of,
            [&](const Key& key, std::span<const JoiningMember<Key>> members) { place(registry, key, members); });
        check_key_index(*this, registry, key_of);
    }

    // Replaces `out` with the members whose key equals `key`, oldest first.
    void find(const entt::registry& /*registry*/, const Key& key, std::vector<entt::entity>& out) const {
        out.clear();
        const auto slot = lookup(key);
        if (slot == kNone) {
            return;
        }
        for (auto member = table_[slot].head; member != kNone; member = next_of(member)) {
            out.push_back(entity_from_bits(member));
        }
    }

    [[nodiscard]] std::size_t size() const noexcept { return members_.size(); }

private:
    static constexpr std::uint32_t kNone      = SparseSlots::kNone;
    static constexpr std::uint32_t kTombstone = kNone - 1;

    struct Slot {
        Key key{};
        std::uint32_t head = kNone;  // kNone: never used; kTombstone: its key left
    };
    struct Entry {
        entt::entity entity{entt::null};  // null while the member leaves
        std::uint32_t next = kNone;
        Key key{};
    };

    [[nodiscard]] std::uint32_t lookup(const Key& key) const noexcept {
        if (table_.empty()) {
            return kNone;
        }
        const auto mask = table_.size() - 1;
        for (auto slot = equality_key_hash(key) & mask;; slot = (slot + 1) & mask) {
            if (table_[slot].head == kNone) {
                return kNone;
            }
            if (table_[slot].head != kTombstone && table_[slot].key == key) {
                return static_cast<std::uint32_t>(slot);
            }
        }
    }

    [[nodiscard]] std::uint32_t next_of(std::uint32_t member) const noexcept {
        return members_[slot_of_.get(entity_from_bits(member))].next;
    }

    void set_next(std::uint32_t member, std::uint32_t next) noexcept {
        members_[slot_of_.get(entity_from_bits(member))].next = next;
    }

    void rehash(std::size_t capacity) {
        std::vector<Slot> old = std::exchange(table_, std::vector<Slot>(capacity));
        used_                 = 0;
        for (const auto& slot : old) {
            if (slot.head != kNone && slot.head != kTombstone) {
                table_[claim(slot.key)] = slot;
            }
        }
    }

    // The slot for a key not in the table: the first unused or tombstoned one.
    [[nodiscard]] std::size_t claim(const Key& key) {
        const auto mask = table_.size() - 1;
        auto slot       = equality_key_hash(key) & mask;
        while (table_[slot].head != kNone && table_[slot].head != kTombstone) {
            slot = (slot + 1) & mask;
        }
        used_ += table_[slot].head == kNone ? 1U : 0U;
        return slot;
    }

    void place(const entt::registry& registry, const Key& key, std::span<const JoiningMember<Key>> members) {
        auto slot = lookup(key);
        if (slot == kNone) {
            if ((used_ + 1) * 2 > table_.size()) {
                rehash(std::max<std::size_t>(16, std::bit_ceil((keys_ + 1) * 4)));
            }
            slot              = static_cast<std::uint32_t>(claim(key));
            table_[slot].key  = key;
            table_[slot].head = kNone;
            ++keys_;
        }
        for (const auto& member : members) {
            slot_of_.set(member.entity, static_cast<std::uint32_t>(members_.size()));
            members_.push_back(Entry{.entity = member.entity, .next = kNone, .key = key});
        }
        chain_merge(registry, table_[slot].head, members, chain_next(), chain_set_next());
    }

    [[nodiscard]] auto chain_next() const noexcept {
        return [this](std::uint32_t member) { return next_of(member); };
    }
    [[nodiscard]] auto chain_set_next() noexcept {
        return [this](std::uint32_t member, std::uint32_t next) { set_next(member, next); };
    }

    void drop(const std::vector<entt::entity>& pending) {
        std::vector<std::uint32_t> slots;
        std::vector<entt::entity> leaving;
        for (const auto entity : pending) {
            const auto index = slot_of_.get(entity);
            if (index == kNone || members_[index].entity != entity) {
                continue;
            }
            slots.push_back(lookup(members_[index].key));
            leaving.push_back(entity);
            members_[index].entity = entt::null;
        }
        for_each_group(slots, [&](std::uint32_t slot, std::size_t count) {
            chain_drop(table_[slot].head, count,
                       [&](std::uint32_t member) {
                           return members_[slot_of_.get(entity_from_bits(member))].entity == entt::null;
                       },
                       chain_next(), chain_set_next());
            if (table_[slot].head == kNone) {
                table_[slot].head = kTombstone;
                --keys_;
            }
        });
        for (const auto entity : leaving) {
            fill_hole(slot_of_.get(entity));
            slot_of_.erase(entity);
        }
    }

    // Moves the last staying member to `hole`, unless the hole is already cut off.
    void fill_hole(std::uint32_t hole) {
        while (!members_.empty() && members_.back().entity == entt::null) {
            members_.pop_back();
        }
        if (hole >= members_.size()) {
            return;
        }
        members_[hole] = members_.back();
        slot_of_.set(members_[hole].entity, hole);
        members_.pop_back();
    }

    BindingIndexTracker tracker_;
    std::vector<Slot> table_;
    std::vector<Entry> members_;
    SparseSlots slot_of_;
    std::size_t used_ = 0;  // slots ever claimed since the last rehash, tombstones included
    std::size_t keys_ = 0;
};

// Orders the members several lookups found oldest first, each once.
inline void merge_equality_candidates(const entt::registry& registry, std::vector<entt::entity>& candidates) {
    std::ranges::sort(candidates, {}, [&](entt::entity entity) { return creation_ordinal(registry, entity); });
    const auto [first, last] = std::ranges::unique(candidates);
    candidates.erase(first, last);
}

// An equality-key component for one value: ints by their bits, entities by
// their full handle, bools as 0 or 1.
[[nodiscard]] inline std::uint64_t equality_key_part(int value) noexcept {
    return static_cast<std::uint64_t>(static_cast<std::uint32_t>(value));
}
[[nodiscard]] inline std::uint64_t equality_key_part(bool value) noexcept {
    return value ? 1U : 0U;
}
[[nodiscard]] inline std::uint64_t equality_key_part(entt::entity value) noexcept {
    return static_cast<std::uint64_t>(entt::to_integral(value));
}
template <typename Enum>
    requires std::is_enum_v<Enum>
[[nodiscard]] std::uint64_t equality_key_part(Enum value) noexcept {
    return static_cast<std::uint64_t>(static_cast<std::underlying_type_t<Enum>>(value));
}

// A dense-key part for one value: ints as themselves, bools as 0 or 1, enums
// by their underlying value.
[[nodiscard]] inline std::int64_t dense_key_part(int value) noexcept {
    return value;
}
[[nodiscard]] inline std::int64_t dense_key_part(bool value) noexcept {
    return value ? 1 : 0;
}
template <typename Enum>
    requires std::is_enum_v<Enum>
[[nodiscard]] std::int64_t dense_key_part(Enum value) noexcept {
    return static_cast<std::int64_t>(static_cast<std::underlying_type_t<Enum>>(value));
}

// `where:` compares in float, so a region is wider than its exact bounds by the rounding error of
// values of size `scale`. An infinite or NaN bound limits nothing.
inline constexpr double kRegionRounding = 0x1p-20;
inline constexpr double kRegionLimit    = 0x1p32;
[[nodiscard]] inline std::int64_t region_first(double bound, double scale) noexcept {
    const double slot = std::floor(bound) - std::floor(scale * kRegionRounding);
    return slot > -kRegionLimit ? static_cast<std::int64_t>(std::min(slot, kRegionLimit))
                                : std::numeric_limits<std::int64_t>::min();
}
[[nodiscard]] inline std::int64_t region_last(double bound, double scale) noexcept {
    const double slot = std::ceil(bound) + std::floor(scale * kRegionRounding);
    return slot < kRegionLimit ? static_cast<std::int64_t>(std::max(slot, -kRegionLimit))
                               : std::numeric_limits<std::int64_t>::max();
}
[[nodiscard]] inline std::int64_t region_first(double bound) noexcept {
    return region_first(bound, std::abs(bound));
}
[[nodiscard]] inline std::int64_t region_last(double bound) noexcept {
    return region_last(bound, std::abs(bound));
}

}  // namespace cactus::runtime::entt_backend
