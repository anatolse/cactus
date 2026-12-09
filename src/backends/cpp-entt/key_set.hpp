#pragma once

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace cactus::runtime::entt_backend {

// The most changed keys a reader holds before it computes in full: a quarter of its domain, at least 64.
[[nodiscard]] constexpr std::size_t delta_cap(std::size_t domain) noexcept {
    return std::max<std::size_t>(64, domain / 4);
}

// Keys each held once, unordered. `Slot` maps a key to a dense slot and names
// the value of a free one.
template <typename Key, typename Slot>
class KeySet {
public:
    // False when the key is already held.
    bool add(Key key) {
        const auto slot = Slot::of(key);
        if (slot >= marked_.size()) {
            marked_.resize(slot + 1, Slot::kFree);
        }
        if (marked_[slot] == key) {
            return false;
        }
        marked_[slot] = key;
        keys_.push_back(key);
        return true;
    }

    [[nodiscard]] std::size_t size() const noexcept { return keys_.size(); }

    // The held keys, unordered, leaving the set empty.
    [[nodiscard]] std::vector<Key> take() {
        for (const auto key : keys_) {
            marked_[Slot::of(key)] = Slot::kFree;
        }
        return std::exchange(keys_, {});
    }

    void release() noexcept {
        keys_   = std::vector<Key>{};
        marked_ = std::vector<Key>{};
    }

private:
    std::vector<Key> keys_;
    std::vector<Key> marked_;
};

}  // namespace cactus::runtime::entt_backend
