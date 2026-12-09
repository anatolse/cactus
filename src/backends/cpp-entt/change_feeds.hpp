#pragma once

#include "backends/cpp-entt/key_set.hpp"
#include "backends/cpp-entt/perf_counters.hpp"
#include "backends/cpp-entt/pair_slot_table.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cactus::runtime::entt_backend {

// Revisions are unique across stores, so a cache never mistakes a new store for the one it read.
[[nodiscard]] inline std::uint64_t next_relation_revision() noexcept {
    static std::atomic<std::uint64_t> next{0};
    return next.fetch_add(1, std::memory_order_relaxed) + 1;
}

// Set when a check build's generated program starts, so runtime code checks too.
[[nodiscard]] inline bool& incremental_check_built() noexcept {
    static bool built = false;
    return built;
}

// A timing test turns the check off to measure skipped runs.
[[nodiscard]] inline bool& incremental_check_enabled() noexcept {
    static bool enabled = true;
    return enabled;
}

[[nodiscard]] inline bool incremental_check_active() noexcept {
    return incremental_check_built() && incremental_check_enabled();
}

class IncrementalCheckFailure : public std::logic_error {
public:
    using std::logic_error::logic_error;
};

[[noreturn]] inline void fail_incremental_check(std::string_view reader, std::string_view problem) {
    throw IncrementalCheckFailure("incremental check: " + std::string(reader) + ": " + std::string(problem));
}

[[nodiscard]] inline std::string keep_row_name(entt::entity entity) {
    return "(" + std::to_string(entt::to_integral(entity)) + ")";
}

struct EntitySlot {
    static constexpr entt::entity kFree = entt::null;
    [[nodiscard]] static std::size_t of(entt::entity entity) noexcept {
        return static_cast<std::size_t>(entt::to_entity(entity));
    }
};

// Changed entities of one reader, each once.
using EntityKeys = KeySet<entt::entity, EntitySlot>;

// Changed relation rows of one reader, by their ends, each once.
class RowKeys {
public:
    using Row = std::pair<entt::entity, entt::entity>;

    bool add(entt::entity from, entt::entity to) {
        if (seen_.find(from, to) != PairSlotTable::kNone) {
            return false;
        }
        seen_.insert(from, to, static_cast<std::uint32_t>(rows_.size()));
        rows_.emplace_back(from, to);
        return true;
    }

    [[nodiscard]] std::size_t size() const noexcept { return rows_.size(); }

    [[nodiscard]] std::vector<Row> take() {
        for (const auto& [from, to] : rows_) {
            seen_.erase(from, to);
        }
        return std::exchange(rows_, {});
    }

    void release() noexcept {
        rows_ = std::vector<Row>{};
        seen_ = PairSlotTable{};
    }

private:
    std::vector<Row> rows_;
    PairSlotTable seen_;
};

// How a reader learns a change of a slot's key: an entity slot gives its
// entity; a relation slot gives one or both of a row's ends, or the row.
enum class FeedEnd : std::uint8_t { Entity, From, To, BothEnds, Row };

// One change of a slot, held until the merge at a parallel level's barrier.
struct FeedWrite {
    enum class Kind : std::uint8_t { All, Entity, Row };

    static constexpr std::uint32_t kNoWriter = std::numeric_limits<std::uint32_t>::max();

    std::uint32_t slot   = 0;
    std::uint32_t writer = kNoWriter;
    Kind kind            = Kind::All;
    entt::entity from    = entt::null;  // the entity, or a row's from end
    entt::entity to      = entt::null;
};

class ChangeFeeds;

// The changes one task of a parallel level made, in the order it made them.
struct FeedWrites {
    ChangeFeeds* feeds = nullptr;
    std::vector<FeedWrite> writes;
};

// While a parallel task runs, the feeds' writes go to its own buffer.
[[nodiscard]] inline FeedWrites*& feed_write_buffer() noexcept {
    thread_local FeedWrites* buffer = nullptr;
    return buffer;
}

// What changed for a reader since it last took its changes.
struct FeedChanges {
    bool all = false;  // anything may have changed: the reader computes in full
    std::vector<entt::entity> entities;
    std::vector<RowKeys::Row> rows;

    [[nodiscard]] bool empty() const noexcept { return !all && entities.empty() && rows.empty(); }
};

// Turns the storage signals of a trait an index follows into touches of its slot.
struct TraitFollower {
    ChangeFeeds* feeds = nullptr;
    std::uint32_t slot = 0;

    void changed(entt::registry& registry, entt::entity entity) const;
};

// The changes of what the program's incremental readers read, one set of feeds
// per registry. A slot is a trait's membership, a `var` field or a relation's
// rows; a reader is a unit the compiler planned, or an index that joins at run
// time. Each reader holds the keys changed since its last take, or "all" once
// more changed than its cap allows, so its memory never depends on how long it waits.
class ChangeFeeds {
public:
    static constexpr std::size_t kMinCap = delta_cap(0);

    ChangeFeeds() = default;
    ChangeFeeds(std::size_t slots, std::size_t readers) { plan(slots, readers); }
    // Followers and relation stores hold its address.
    ChangeFeeds(const ChangeFeeds&)            = delete;
    ChangeFeeds& operator=(const ChangeFeeds&) = delete;
    ChangeFeeds(ChangeFeeds&&)                 = delete;
    ChangeFeeds& operator=(ChangeFeeds&&)      = delete;
    ~ChangeFeeds()                             = default;

    // The program's planned slots and readers come first; slots and readers made at run time follow them.
    void plan(std::size_t slots, std::size_t readers) {
        assert(versions_.empty() && readers_.empty());
        versions_.resize(slots, 0);
        subscribers_.resize(slots);
        readers_.resize(readers);
        outputs_.resize(readers, 0);
        planned_ = true;
    }

    [[nodiscard]] bool planned() const noexcept { return planned_; }

    // Unique across feeds; a reset starts a new world, so a cache built for another one rebuilds.
    [[nodiscard]] std::uint64_t world() const noexcept { return world_; }

    // `reader` learns each key of `slot` that changes, seen through `end`.
    void read(std::uint32_t slot, std::uint32_t reader, FeedEnd end = FeedEnd::Entity) {
        subscribe(slot, {.reader = reader, .end = end, .whole = false});
    }

    // `reader` learns only that something in `slot` changed.
    void read_whole(std::uint32_t slot, std::uint32_t reader) {
        subscribe(slot, {.reader = reader, .end = FeedEnd::Entity, .whole = true});
    }

    // The reader of `owner`, made on its first call. Readers made at run time may join from parallel tasks.
    [[nodiscard]] std::uint32_t reader_of(const void* owner) {
        const std::scoped_lock guard(*lock_);
        const auto [found, made] = owners_.try_emplace(owner, static_cast<std::uint32_t>(readers_.size()));
        if (made) {
            readers_.emplace_back();
        }
        return found->second;
    }

    // The slot of the trait whose type is `type`; nullopt until one is made or named.
    [[nodiscard]] std::optional<std::uint32_t> trait_slot(entt::id_type type) const {
        const std::scoped_lock guard(*lock_);
        const auto found = traits_.find(type);
        return found == traits_.end() ? std::nullopt : std::optional{found->second};
    }

    // Names a planned slot as the slot of trait `type`.
    void name_trait(entt::id_type type, std::uint32_t slot) {
        const std::scoped_lock guard(*lock_);
        traits_.insert_or_assign(type, slot);
    }

    // A new slot, for a relation's rows.
    [[nodiscard]] std::uint32_t add_slot() {
        const std::scoped_lock guard(*lock_);
        return push_slot();
    }

    // A new slot for trait `type`, with the follower its storage signals call.
    [[nodiscard]] TraitFollower& add_trait_slot(entt::id_type type) {
        const std::scoped_lock guard(*lock_);
        const auto slot = push_slot();
        traits_.insert_or_assign(type, slot);
        return followers_.emplace_back(TraitFollower{.feeds = this, .slot = slot});
    }

    // The follower of planned `slot`, made on first use.
    [[nodiscard]] TraitFollower& follower_of(std::uint32_t slot) {
        const std::scoped_lock guard(*lock_);
        const auto found = std::ranges::find(followers_, slot, &TraitFollower::slot);
        return found != followers_.end() ? *found : followers_.emplace_back(TraitFollower{.feeds = this, .slot = slot});
    }

    // Without an entity, every key may have changed. The writing reader's own set is left alone.
    void touch(std::uint32_t slot,
               std::optional<entt::entity> entity  = std::nullopt,
               std::optional<std::uint32_t> writer = std::nullopt) {
        record({.slot   = slot,
                .writer = writer.value_or(FeedWrite::kNoWriter),
                .kind   = entity.has_value() ? FeedWrite::Kind::Entity : FeedWrite::Kind::All,
                .from   = entity.value_or(entt::entity{entt::null})});
    }

    // A row of a relation slot was added, erased or changed.
    void touch_row(std::uint32_t slot,
                   entt::entity from,
                   entt::entity to,
                   std::optional<std::uint32_t> writer = std::nullopt) {
        record({.slot   = slot,
                .writer = writer.value_or(FeedWrite::kNoWriter),
                .kind   = FeedWrite::Kind::Row,
                .from   = from,
                .to     = to});
    }

    // At a parallel level's barrier: the writes its tasks buffered, in task order.
    void merge(std::vector<FeedWrite>& writes) {
        for (const auto& write : writes) {
            apply(write);
        }
        writes.clear();
    }

    // The changes since `reader` last took them, leaving it with none.
    [[nodiscard]] FeedChanges take(std::uint32_t reader) {
        const std::scoped_lock guard(*lock_);
        auto& state = readers_[reader];
        FeedChanges changes;
        changes.all      = std::exchange(state.all, false);
        changes.entities = state.entities.take();
        changes.rows     = state.rows.take();
        return changes;
    }

    // Bounds what `reader` holds from now on by the size of its domain.
    void limit(std::uint32_t reader, std::size_t domain) {
        const std::scoped_lock guard(*lock_);
        readers_[reader].cap = delta_cap(domain);
    }

    // A check build's reader: it holds every key and does no work.
    void check_reader(std::uint32_t reader) {
        const std::scoped_lock guard(*lock_);
        readers_[reader].cap  = std::numeric_limits<std::size_t>::max();
        readers_[reader].work = false;
    }

    // The world was replaced or changed in ways no slot saw: every reader computes in full.
    void reset() {
        world_ = next_relation_revision();
        for (auto& reader : readers_) {
            mark_all(reader);
        }
    }

    [[nodiscard]] std::uint64_t version(std::size_t slot) const noexcept {
        return versions_[slot];
    }

    // The version of what `reader` keeps right after its own commit command applied.
    void record_output(std::size_t reader, std::uint64_t version) noexcept { outputs_[reader] = version; }

    // Whether something other than `reader`'s own commands changed what it keeps.
    [[nodiscard]] bool output_changed(std::size_t reader, std::uint64_t version) const noexcept {
        return version != outputs_[reader];
    }

private:
    struct Subscriber {
        std::uint32_t reader = 0;
        FeedEnd end          = FeedEnd::Entity;
        bool whole           = false;

        friend bool operator==(const Subscriber&, const Subscriber&) = default;
    };

    struct Reader {
        EntityKeys entities;
        RowKeys rows;
        std::size_t cap = kMinCap;
        bool all        = true;  // a reader that never ran computes in full
        bool work       = true;  // its keys count as work
    };

    std::uint32_t push_slot() {
        const auto slot = static_cast<std::uint32_t>(versions_.size());
        versions_.push_back(0);
        subscribers_.emplace_back();
        return slot;
    }

    void subscribe(std::uint32_t slot, const Subscriber& subscriber) {
        const std::scoped_lock guard(*lock_);
        auto& subscribers = subscribers_[slot];
        if (std::ranges::find(subscribers, subscriber) == subscribers.end()) {
            subscribers.push_back(subscriber);
        }
    }

    // Parallel tasks buffer their writes; only the main thread changes the sets.
    void record(const FeedWrite& write) {
        if (auto* buffer = feed_write_buffer(); buffer != nullptr) {
            buffer->feeds = this;
            buffer->writes.push_back(write);
            return;
        }
        apply(write);
    }

    void apply(const FeedWrite& write) {
        versions_[write.slot] = next_relation_revision();
        for (const auto& subscriber : subscribers_[write.slot]) {
            if (write.writer == subscriber.reader) {
                continue;
            }
            auto& reader = readers_[subscriber.reader];
            if (write.kind == FeedWrite::Kind::All || subscriber.whole) {
                mark_all(reader);
            } else if (write.kind == FeedWrite::Kind::Entity) {
                mark_entity(reader, write.from);
            } else {
                mark_row(reader, subscriber.end, write.from, write.to);
            }
        }
    }

    static void mark_all(Reader& reader) noexcept {
        if (!reader.all) {
            reader.all = true;
            reader.entities.release();
            reader.rows.release();
        }
    }

    // A new key past the cap turns the set into "all", which later marks only test.
    static void counted(Reader& reader, bool added) {
        if (!added) {
            return;
        }
        if (reader.work) {
            count_change_key();
        }
        if (reader.entities.size() + reader.rows.size() > reader.cap) {
            mark_all(reader);
        }
    }

    static void mark_entity(Reader& reader, entt::entity entity) {
        if (!reader.all) {
            counted(reader, reader.entities.add(entity));
        }
    }

    static void mark_row(Reader& reader, FeedEnd end, entt::entity from, entt::entity to) {
        if (reader.all) {
            return;
        }
        switch (end) {
            case FeedEnd::Row:
                counted(reader, reader.rows.add(from, to));
                return;
            case FeedEnd::Entity:
            case FeedEnd::BothEnds:
                mark_entity(reader, from);
                mark_entity(reader, to);
                return;
            case FeedEnd::From:
                mark_entity(reader, from);
                return;
            case FeedEnd::To:
                mark_entity(reader, to);
                return;
        }
        std::unreachable();
    }

    std::vector<std::uint64_t> versions_;
    std::vector<std::vector<Subscriber>> subscribers_;
    std::vector<Reader> readers_;
    std::vector<std::uint64_t> outputs_;
    std::unordered_map<const void*, std::uint32_t> owners_;
    std::unordered_map<entt::id_type, std::uint32_t> traits_;
    std::deque<TraitFollower> followers_;  // signals hold their addresses
    std::uint64_t world_ = next_relation_revision();
    bool planned_        = false;
    // Guards what readers joining at run time, from parallel tasks too, change: the reader and slot lists.
    std::unique_ptr<std::mutex> lock_ = std::make_unique<std::mutex>();
};

// The feeds of `registry`, made on first use; generated code plans them before any pass runs.
[[nodiscard]] inline ChangeFeeds& change_feeds(entt::registry& registry) {
    if (auto* found = registry.ctx().find<ChangeFeeds>(); found != nullptr) {
        return *found;
    }
    return registry.ctx().emplace<ChangeFeeds>();
}

// The world `registry` holds; 0 before it has feeds.
[[nodiscard]] inline std::uint64_t world_of(const entt::registry& registry) noexcept {
    const auto* feeds = registry.ctx().find<ChangeFeeds>();
    return feeds == nullptr ? 0 : feeds->world();
}

// A new world: every incremental reader computes in full and every cache built for the world
// rebuilds. Initialize, load and restore start one.
inline void reset_world(entt::registry& registry) {
    change_feeds(registry).reset();
}

// Host code calls this after it changed the world other than through patch, replace, emplace and remove.
inline void announce_world_changed(entt::registry& registry) {
    reset_world(registry);
}

inline void TraitFollower::changed(entt::registry& /*registry*/, entt::entity entity) const {
    feeds->touch(slot, entity);
}

template <typename Trait>
void connect_follower(entt::registry& registry, TraitFollower& follower) {
    registry.on_construct<Trait>().template connect<&TraitFollower::changed>(follower);
    registry.on_update<Trait>().template connect<&TraitFollower::changed>(follower);
    registry.on_destroy<Trait>().template connect<&TraitFollower::changed>(follower);
}

// The slot that follows Trait's membership and patches in `registry`, made on first use.
template <typename Trait>
[[nodiscard]] std::uint32_t follow_trait(entt::registry& registry, ChangeFeeds& feeds) {
    if (const auto slot = feeds.trait_slot(entt::type_hash<Trait>::value())) {
        return *slot;
    }
    auto& follower = feeds.add_trait_slot(entt::type_hash<Trait>::value());
    connect_follower<Trait>(registry, follower);
    return follower.slot;
}

// Trait's membership and patches in `registry` mark planned `slot`; connecting again adds nothing.
template <typename Trait>
void follow_planned_trait(entt::registry& registry, ChangeFeeds& feeds, std::uint32_t slot) {
    connect_follower<Trait>(registry, feeds.follower_of(slot));
}

}  // namespace cactus::runtime::entt_backend
