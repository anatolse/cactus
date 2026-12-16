#pragma once

#include "backends/cpp-entt/binding_index.hpp"
#include "backends/cpp-entt/change_feeds.hpp"
#include "backends/cpp-entt/creation_order.hpp"
#include "backends/cpp-entt/perf_counters.hpp"
#include "backends/cpp-entt/relation_store.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace cactus::runtime::entt_backend {

// Which end of a row the fixed entity holds.
enum class FixedEnd : std::uint8_t { From, To };

// Only Trait's membership in `registry`, not its patches, marks the slot made on first use.
template <typename Trait>
struct MembershipOf {};

template <typename Trait>
[[nodiscard]] std::uint32_t follow_membership(entt::registry& registry, ChangeFeeds& feeds) {
    const auto key = entt::type_hash<MembershipOf<Trait>>::value();
    if (const auto slot = feeds.trait_slot(key)) {
        return *slot;
    }
    auto& follower = feeds.add_trait_slot(key);
    registry.on_construct<Trait>().template connect<&TraitFollower::changed>(follower);
    registry.on_destroy<Trait>().template connect<&TraitFollower::changed>(follower);
    return follower.slot;
}

// The entities a pass visits, oldest first, held from run to run: each carries every
// trait in Required, none in Excluded, and a row of Row with a fixed entity at one end.
// A run rechecks only the entities whose traits or rows changed since the last one.
// Structural changes apply only at commit, so the rows never change while a pass
// iterates them.
template <typename Row, FixedEnd End, typename Exclusion, typename... Required>
class HeldRows;

template <typename Row, FixedEnd End, typename... Excluded, typename... Required>
class HeldRows<Row, End, entt::exclude_t<Excluded...>, Required...> {
public:
    [[nodiscard]] const std::vector<entt::entity>& rows(entt::registry& registry,
                                                        entt::entity fixed,
                                                        std::string_view pass) {
        auto& feeds       = change_feeds(registry);
        const auto reader = feeds.reader_of(this);
        const auto& store = relation_store<Row>(registry);
        if (built_.stale(registry) || fixed != fixed_) {
            (feeds.read(follow_membership<Required>(registry, feeds), reader), ...);
            (feeds.read(follow_membership<Excluded>(registry, feeds), reader), ...);
            feeds.read(follow_relation<Row>(registry, feeds), reader, End == FixedEnd::From ? FeedEnd::To : FeedEnd::From);
            (void)feeds.take(reader);
            built_.stamp(registry);
            fixed_ = fixed;
            rebuild(registry, store);
        } else {
            feeds.limit(reader, rows_.size());
            catch_up(registry, store, feeds.take(reader));
        }
        if (incremental_check_active()) {
            check(registry, store, pass);
        }
        return rows_;
    }

    // How many times the rows were sorted from every row of the fixed entity.
    [[nodiscard]] std::size_t rebuilds() const noexcept { return rebuilds_; }

    // How many changed entities runs rechecked.
    [[nodiscard]] std::size_t rechecks() const noexcept { return rechecks_; }

private:
    using Store = RelationStore<Row>;

    [[nodiscard]] static bool carries(const entt::registry& registry, entt::entity entity) {
        return registry.valid(entity) && registry.all_of<Required...>(entity) &&
               !(registry.all_of<Excluded>(entity) || ...);
    }

    [[nodiscard]] bool member(const entt::registry& registry, const Store& store, entt::entity entity) const {
        if constexpr (End == FixedEnd::From) {
            return carries(registry, entity) && store.contains(fixed_, entity);
        } else {
            return carries(registry, entity) && store.contains(entity, fixed_);
        }
    }

    // The members found from the fixed entity's rows, in row order.
    [[nodiscard]] std::vector<entt::entity> members(const entt::registry& registry, const Store& store) const {
        std::vector<entt::entity> found;
        if constexpr (End == FixedEnd::From) {
            store.for_each_from(fixed_, [&](const auto& entry) { found.push_back(entry.to); });
        } else {
            store.for_each_to(fixed_, [&](const auto& entry) { found.push_back(entry.from); });
        }
        std::erase_if(found, [&](entt::entity entity) { return !carries(registry, entity); });
        return found;
    }

    void rebuild(const entt::registry& registry, const Store& store) {
        rows_ = creation_ordered(registry, members(registry, store));
        ++rebuilds_;
    }

    void catch_up(const entt::registry& registry, const Store& store, FeedChanges changes) {
        if (changes.all) {
            rebuild(registry, store);
            return;
        }
        auto& changed = changes.entities;
        if (changed.empty()) {
            return;
        }
        std::ranges::sort(changed);
        const auto [first, last] = std::ranges::unique(changed);
        changed.erase(first, last);
        count_maintained_row_updates(changed.size());
        rechecks_ += changed.size();
        std::erase_if(rows_, [&](entt::entity entity) { return std::ranges::binary_search(changed, entity); });
        std::erase_if(changed, [&](entt::entity entity) { return !member(registry, store, entity); });
        if (changed.empty()) {
            return;
        }
        sort_unique_in_creation_order(registry, changed);
        const auto ordinal = [&](entt::entity entity) { return creation_ordinal(registry, entity); };
        merged_.clear();
        std::ranges::merge(rows_, changed, std::back_inserter(merged_), {}, ordinal, ordinal);
        rows_.swap(merged_);
    }

    // Sorts without counting, so a check build counts the same work.
    void check(const entt::registry& registry, const Store& store, std::string_view pass) const {
        auto expected = members(registry, store);
        sort_unique_in_creation_order(registry, expected);
        const auto [held, want] = std::ranges::mismatch(rows_, expected);
        if (held == rows_.end() && want == expected.end()) {
            return;
        }
        const auto entity = want != expected.end() ? *want : *held;
        fail_incremental_check(std::string("held rows of ") + std::string(pass),
                               "differ from a fresh computation at " + keep_row_name(entity));
    }

    WorldStamp built_;
    entt::entity fixed_ = entt::null;
    std::vector<entt::entity> rows_;
    std::vector<entt::entity> merged_;
    std::size_t rebuilds_ = 0;
    std::size_t rechecks_ = 0;
};

}  // namespace cactus::runtime::entt_backend
