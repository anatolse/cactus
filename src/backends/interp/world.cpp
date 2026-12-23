#include "backends/interp/world.hpp"

#include "common/value_text.hpp"

#include <algorithm>
#include <ranges>
#include <utility>

namespace cactus::interp {

World::World(std::vector<TraitSchema> schemas, std::vector<RelationSchema> relations)
    : schemas_(std::move(schemas))
    , relations_(std::move(relations))
    , rows_(relations_.size()) {}

std::uint64_t World::issue() {
    return ++issued_;
}

void World::make_live(std::uint64_t id, std::string origin) {
    ranks_.emplace(id, next_ordinal_ + 1);
    by_rank_.push_back(id);
    ordinals_.emplace(id, next_ordinal_++);
    traits_.try_emplace(id);
    origins_.insert_or_assign(id, std::move(origin));
}

bool World::is_live(std::uint64_t id) const {
    return ordinals_.contains(id);
}

void World::destroy(std::uint64_t id) {
    ordinals_.erase(id);
    traits_.erase(id);
    for (auto& table : projected_ | std::views::values) {
        table.erase(id);
    }
    for (auto& rows : rows_) {
        std::erase_if(rows, [&](const RelationRow& row) { return row.from == id || row.to == id; });
    }
}

bool World::has(std::uint64_t id, TraitIndex trait) const {
    return schemas_.at(trait).variants.empty() ? record(id, trait) != nullptr : variant(id, trait).has_value();
}

std::optional<std::size_t> World::variant(std::uint64_t id, TraitIndex slot) const {
    const auto& variants = schemas_.at(slot).variants;
    const auto found     = std::ranges::find_if(variants, [&](TraitIndex trait) { return record(id, trait) != nullptr; });
    return found == variants.end() ? std::nullopt : std::optional(static_cast<std::size_t>(found - variants.begin()));
}

void World::put(std::uint64_t id, TraitIndex trait, Record values) {
    const auto found = traits_.find(id);
    if (found != traits_.end()) {
        found->second.insert_or_assign(trait, std::move(values));
    }
}

void World::project(std::uint64_t id, TraitIndex trait, Record values) {
    if (is_live(id)) {
        projected_[trait].insert_or_assign(id, std::move(values));
    }
}

void World::clear_projected(TraitIndex trait) {
    projected_.erase(trait);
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
    for (std::size_t relation = 0; relation < relations_.size(); ++relation) {
        const auto& schema = relations_[relation];
        std::erase_if(rows_[relation], [&](const RelationRow& row) {
            return (row.from == id && !has(id, schema.from_trait)) || (row.to == id && !has(id, schema.to_trait));
        });
    }
    return std::move(node.mapped());
}

void World::put_row(RelationIndex relation, std::uint64_t from, std::uint64_t to, Record values) {
    auto& rows       = rows_.at(relation);
    const auto found = std::ranges::find_if(rows, [&](const RelationRow& row) { return row.from == from && row.to == to; });
    if (found != rows.end()) {
        found->values = std::move(values);
        return;
    }
    rows.push_back(RelationRow{.from = from, .to = to, .values = std::move(values)});
}

void World::erase_rows(RelationIndex relation, std::optional<std::uint64_t> from, std::optional<std::uint64_t> to) {
    std::erase_if(rows_.at(relation), [&](const RelationRow& row) {
        return (!from.has_value() || row.from == *from) && (!to.has_value() || row.to == *to);
    });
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
    return std::views::iota(TraitIndex{0}, schemas_.size()) |
           std::views::filter([&](TraitIndex trait) { return !schemas_[trait].projected && has(id, trait); }) |
           std::ranges::to<std::vector>();
}

std::uint64_t World::rank(std::uint64_t id) const {
    const auto found = ranks_.find(id);
    return found == ranks_.end() ? 0 : found->second;
}

std::uint64_t World::identity_of_rank(std::uint64_t rank) const {
    return rank == 0 || rank > by_rank_.size() ? 0 : by_rank_[rank - 1];
}

const std::string& World::origin(std::uint64_t id) const {
    return origins_.at(id);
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
        for (TraitIndex trait = 0; trait < schemas_.size(); ++trait) {
            if (const auto held = variant(id, trait); held.has_value()) {
                const auto slot = rank + " " + schemas_[trait].canonical;
                text += slot + " state " + std::to_string(*held) + "\n" + slot + ".index = " + std::to_string(*held) + "\n";
            }
            const auto* values = record(id, trait);
            if (values == nullptr) {
                continue;
            }
            const auto& schema = schemas_[trait];
            if (schema.fields.empty()) {
                text += rank + " " + schema.canonical + "\n";
            }
            for (std::size_t field = 0; field < schema.fields.size(); ++field) {
                text += rank + " " + schema.canonical + "." + schema.fields[field] + " = " +
                        value_text(values->at(field), identity) + "\n";
            }
        }
    }
    for (std::size_t relation = 0; relation < relations_.size(); ++relation) {
        const auto& schema = relations_[relation];
        for (const auto& row : rows_[relation]) {
            const auto owner = schema.canonical + "(" + identity_text(row.from) + ", " + identity_text(row.to) + ")";
            text += owner + "\n";
            for (std::size_t field = 0; field < schema.fields.size(); ++field) {
                text += owner + "." + schema.fields[field] + " = " + value_text(row.values.at(field), identity) + "\n";
            }
        }
    }
    return text;
}

}  // namespace cactus::interp
