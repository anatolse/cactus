#pragma once

#include <entt/entt.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace cactus::runtime::entt_backend {

// Ordered entity pair -> row slot. Linear probing with backward-shift
// deletion keeps the table free of tombstones, so a steady add/remove cycle
// never allocates.
class PairSlotTable {
public:
    static constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

    [[nodiscard]] std::uint32_t find(entt::entity from, entt::entity to) const noexcept;
    // The pair must not be present.
    void insert(entt::entity from, entt::entity to, std::uint32_t slot);
    void erase(entt::entity from, entt::entity to) noexcept;
    void clear() noexcept;

private:
    struct Bucket {
        std::uint64_t key  = 0;
        std::uint32_t slot = kNone;
    };

    [[nodiscard]] static std::uint64_t key_of(entt::entity from, entt::entity to) noexcept;
    [[nodiscard]] std::size_t home_of(std::uint64_t key) const noexcept;
    void grow();

    std::vector<Bucket> buckets_;
    std::size_t size_ = 0;
};

}  // namespace cactus::runtime::entt_backend
