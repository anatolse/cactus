#pragma once

#include "backends/cpp-entt/binding_index.hpp"
#include "backends/cpp-entt/creation_order.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace cactus::runtime::entt_backend {

// One running fold per key. The items of a key come in creation order, or newest first, and
// each takes the state its older (newer) members have left, so every member is folded once.
template <std::size_t K, typename State>
class PrefixWalks {
public:
    using Key = std::array<std::uint64_t, K>;

    struct Walk {
        Key key{};
        std::size_t begin = 0;  // the members not folded yet
        std::size_t end   = 0;
        State state{};
    };

    // Drops every walk; at most `items` keys follow.
    void restart(std::size_t items) {
        restart_buffer(slots_);
        restart_buffer(walks_);
        restart_buffer(members_);
        slots_.assign(std::bit_ceil(std::max<std::size_t>(items, 1) * 2), kFree);
    }

    // The walk of `key`. `collect` appends its members, oldest first, the first time.
    template <typename Collect>
    [[nodiscard]] Walk& at(const Key& key, const Collect& collect) {
        const auto mask = slots_.size() - 1;
        auto slot       = equality_key_hash(key) & mask;
        while (slots_[slot] != kFree) {
            if (walks_[slots_[slot]].key == key) {
                return walks_[slots_[slot]];
            }
            slot = (slot + 1) & mask;
        }
        slots_[slot]     = static_cast<std::uint32_t>(walks_.size());
        const auto begin = members_.size();
        collect(members_);
        return walks_.emplace_back(Walk{.key = key, .begin = begin, .end = members_.size()});
    }

    template <typename Fold>
    void fold_older(const entt::registry& registry, entt::entity item, Walk& walk, const Fold& fold) const {
        const auto born = creation_ordinal(registry, item);
        while (walk.begin < walk.end && creation_ordinal(registry, members_[walk.begin]) < born) {
            fold(walk.state, members_[walk.begin]);
            ++walk.begin;
        }
    }

    template <typename Fold>
    void fold_newer(const entt::registry& registry, entt::entity item, Walk& walk, const Fold& fold) const {
        const auto born = creation_ordinal(registry, item);
        while (walk.begin < walk.end && creation_ordinal(registry, members_[walk.end - 1]) > born) {
            --walk.end;
            fold(walk.state, members_[walk.end]);
        }
    }

private:
    static constexpr std::uint32_t kFree = std::numeric_limits<std::uint32_t>::max();

    std::vector<std::uint32_t> slots_;  // at least half free, so a probe ends
    std::vector<Walk> walks_;
    std::vector<entt::entity> members_;
};

}  // namespace cactus::runtime::entt_backend
