#pragma once

#include "backends/cpp-entt/change_feeds.hpp"
#include "backends/cpp-entt/creation_order.hpp"
#include "backends/cpp-entt/key_set.hpp"

#include <entt/entt.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cactus::runtime::entt_backend {

// One field fold: phase handlers that write the same fields by overwrites and joins. Within an
// activation, the first member to run finds the entities whose inputs changed for all members,
// each member runs at its own place for those entities only, and a field's readers learn its
// net change once its last writer ran.
class FoldRun {
public:
    enum class Mode : std::uint8_t { Step, Collect, Check };

    // `writers[f]`: how many members write field `f`.
    FoldRun(std::vector<std::size_t> writers, std::size_t members)
        : writers_(std::move(writers)), pending_(writers_.size(), 0), gates_(members, kGateUnknown) {}

    [[nodiscard]] Mode mode() const noexcept { return mode_; }
    void set_mode(Mode mode) noexcept { mode_ = mode; }

    // Starts the activation's run; false when a member already started it.
    [[nodiscard]] bool begin() {
        if (left_ > 0) {
            return false;
        }
        left_    = gates_.size();
        pending_ = writers_;
        dirty_   = std::vector<entt::entity>{};
        return true;
    }

    // A member's `when:` gate; a gate that opened or closed changes what every target ends with.
    void note_gate(std::size_t member, bool open) {
        const auto state = open ? kGateOpen : kGateClosed;
        if (std::exchange(gates_[member], state) != state) {
            dirty_.reset();
        }
    }

    void run_whole() noexcept { dirty_.reset(); }

    void add(std::span<const entt::entity> entities) {
        if (dirty_.has_value()) {
            dirty_->insert(dirty_->end(), entities.begin(), entities.end());
        }
    }

    // The fold reader's changes: outside writes of a fold field.
    void add_outside(FeedChanges changes) {
        if (changes.all) {
            dirty_.reset();
        }
        add(changes.entities);
    }

    // Ends collection: the live targets, oldest first, or a whole run when they cost as much.
    void settle(const entt::registry& registry, std::size_t domain) {
        if (!dirty_.has_value()) {
            return;
        }
        std::erase_if(*dirty_, [&](entt::entity entity) { return !registry.valid(entity); });
        sort_unique_in_creation_order(registry, *dirty_);
        if (dirty_->size() * 4 > domain && dirty_->size() > delta_cap(0)) {
            dirty_.reset();
            return;
        }
        marked_.clear();
        for (const auto entity : *dirty_) {
            const auto slot = EntitySlot::of(entity);
            if (slot >= marked_.size()) {
                marked_.resize(slot + 1, false);
            }
            marked_[slot] = true;
        }
    }

    // The entities this activation runs for; nullopt for every row.
    [[nodiscard]] const std::optional<std::vector<entt::entity>>& dirty() const noexcept { return dirty_; }

    [[nodiscard]] bool idle() const noexcept { return dirty_.has_value() && dirty_->empty(); }

    [[nodiscard]] bool contains(entt::entity entity) const noexcept {
        const auto slot = EntitySlot::of(entity);
        return !dirty_.has_value() || (slot < marked_.size() && marked_[slot]);
    }

    // A writer of field `field` left; true when it was the field's last.
    [[nodiscard]] bool leave_field(std::size_t field) noexcept { return --pending_[field] == 0; }

    // A member left; true when it was the last of the activation.
    [[nodiscard]] bool leave() noexcept { return --left_ == 0; }

private:
    static constexpr std::int8_t kGateUnknown = -1;
    static constexpr std::int8_t kGateClosed  = 0;
    static constexpr std::int8_t kGateOpen    = 1;

    std::vector<std::size_t> writers_;
    std::vector<std::size_t> pending_;
    std::vector<std::int8_t> gates_;
    std::optional<std::vector<entt::entity>> dirty_;
    std::vector<bool> marked_;
    std::size_t left_ = 0;
    Mode mode_        = Mode::Step;
};

// A fold field's values before its fold's first member ran.
template <typename Value>
using FoldCopies = std::vector<std::pair<entt::entity, Value>>;

// Copies `field` of `Trait` for every entity that has it.
template <typename Trait, typename Value, typename Field>
void copy_whole_fold_field(const entt::registry& registry, FoldCopies<Value>& copies, Field field) {
    copies.clear();
    for (const auto [entity, value] : registry.view<const Trait>().each()) {
        copies.emplace_back(entity, field(value));
    }
}

// Copies `field` of `Trait` for the fold's entities.
template <typename Trait, typename Value, typename Field>
void copy_fold_field(const entt::registry& registry, const FoldRun& run, FoldCopies<Value>& copies, Field field) {
    if (!run.dirty().has_value()) {
        copy_whole_fold_field<Trait>(registry, copies, field);
        return;
    }
    copies.clear();
    const auto* pool = registry.storage<Trait>();
    if (pool == nullptr) {
        return;
    }
    for (const auto entity : *run.dirty()) {
        if (pool->contains(entity)) {
            copies.emplace_back(entity, field(pool->get(entity)));
        }
    }
}

// Calls `changed(entity)` for each copied entity whose `field` of `Trait` no longer equals its copy.
template <typename Trait, typename Value, typename Field, typename Same, typename Changed>
void each_changed_fold_field(const entt::registry& registry,
                             const FoldCopies<Value>& copies,
                             Field field,
                             Same same,
                             Changed changed) {
    const auto* pool = registry.storage<Trait>();
    if (pool == nullptr) {
        return;
    }
    for (const auto& [entity, before] : copies) {
        if (pool->contains(entity) && !same(before, field(pool->get(entity)))) {
            changed(entity);
        }
    }
}

[[noreturn]] inline void fail_fold_check(std::string_view rule, std::string_view field, entt::entity entity) {
    throw IncrementalCheckFailure("fold check: rule " + std::string(rule) + ": field " + std::string(field) +
                                  " of entity " + std::to_string(entt::to_integral(entity)) +
                                  " differs from a run of every member over every row");
}

}  // namespace cactus::runtime::entt_backend
