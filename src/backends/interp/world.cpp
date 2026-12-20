#include "backends/interp/world.hpp"

#include "common/value_text.hpp"

#include <algorithm>
#include <ranges>
#include <utility>

namespace cactus::interp {

World::World(std::vector<TraitSchema> schemas)
    : schemas_(std::move(schemas)) {}

std::uint64_t World::issue() {
    return ++issued_;
}

void World::make_live(std::uint64_t id) {
    ranks_.emplace(id, next_ordinal_ + 1);
    ordinals_.emplace(id, next_ordinal_++);
    traits_.try_emplace(id);
}

bool World::is_live(std::uint64_t id) const {
    return ordinals_.contains(id);
}

void World::destroy(std::uint64_t id) {
    ordinals_.erase(id);
    traits_.erase(id);
}

bool World::has(std::uint64_t id, TraitIndex trait) const {
    return record(id, trait) != nullptr;
}

void World::put(std::uint64_t id, TraitIndex trait, Record values) {
    const auto found = traits_.find(id);
    if (found != traits_.end()) {
        found->second.insert_or_assign(trait, std::move(values));
    }
}

std::optional<Record> World::take(std::uint64_t id, TraitIndex trait) {
    const auto found = traits_.find(id);
    if (found == traits_.end()) {
        return std::nullopt;
    }
    auto node = found->second.extract(trait);
    if (node.empty()) {
        return std::nullopt;
    }
    return std::move(node.mapped());
}

std::vector<std::uint64_t> World::live_entities() const {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> by_ordinal;
    by_ordinal.reserve(ordinals_.size());
    for (const auto& [id, ordinal] : ordinals_) {
        by_ordinal.emplace_back(ordinal, id);
    }
    std::ranges::sort(by_ordinal);
    return by_ordinal | std::views::values | std::ranges::to<std::vector>();
}

std::vector<TraitIndex> World::traits_of(std::uint64_t id) const {
    const auto found = traits_.find(id);
    if (found == traits_.end()) {
        return {};
    }
    return found->second | std::views::keys | std::ranges::to<std::vector>();
}

std::uint64_t World::rank(std::uint64_t id) const {
    const auto found = ranks_.find(id);
    return found == ranks_.end() ? 0 : found->second;
}

std::string World::identity_text(std::uint64_t id) const {
    return value_text::identity(rank(id), is_live(id));
}

std::string World::dump() const {
    const auto identity = [this](std::uint64_t id) { return identity_text(id); };
    std::string text;
    for (const auto id : live_entities()) {
        const auto rank = identity_text(id);
        text += rank + "\n";
        for (const auto& [trait, values] : traits_.at(id)) {
            const auto& schema = schemas_.at(trait);
            if (schema.fields.empty()) {
                text += rank + " " + schema.canonical + "\n";
            }
            for (std::size_t field = 0; field < schema.fields.size(); ++field) {
                text += rank + " " + schema.canonical + "." + schema.fields[field] + " = " +
                        value_text(values.at(field), identity) + "\n";
            }
        }
    }
    return text;
}

}  // namespace cactus::interp
