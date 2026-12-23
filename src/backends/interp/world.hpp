#pragma once

#include "backends/interp/value.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace cactus::interp {

using TraitIndex = std::size_t;

// A trait's canonical id and field names. A world's schemas are sorted by canonical id,
// so a trait's index is its canonical order.
struct TraitSchema {
    std::string canonical;
    std::vector<std::string> fields;
    bool projected = false;            // its values are in the trait's projected table
    std::vector<TraitIndex> variants;  // a state's slot: its variants' traits, in declaration order
};

using Record     = std::vector<Value>;  // one value per field, in declaration order

// A stored or kept relation: its canonical id, field names and the trait each end must carry.
struct RelationSchema {
    std::string canonical;
    std::vector<std::string> fields;
    TraitIndex from_trait = 0;
    TraitIndex to_trait   = 0;
};

using RelationIndex = std::size_t;

struct RelationRow {
    std::uint64_t from = 0;
    std::uint64_t to   = 0;
    Record values;
};

// The world `⟨Iss, L, ord, M, V, Rows, P⟩` of the activation semantics model, in ordered containers
// only, so every walk is in issue, creation, position or canonical order.
class World {
public:
    explicit World(std::vector<TraitSchema> schemas, std::vector<RelationSchema> relations = {});

    // A fresh identity; it is not live until make_live.
    [[nodiscard]] std::uint64_t issue();
    // `origin` is the canonical node string of the declaration or template node that made it.
    void make_live(std::uint64_t id, std::string origin = {});
    [[nodiscard]] bool is_live(std::uint64_t id) const;
    // A stale handle is a no-op. The entity's relation rows go with it.
    void destroy(std::uint64_t id);

    // For a state's slot, whether the entity is in any variant.
    [[nodiscard]] bool has(std::uint64_t id, TraitIndex trait) const;
    // The declaration index of the variant the entity is in, for a state's slot.
    [[nodiscard]] std::optional<std::size_t> variant(std::uint64_t id, TraitIndex slot) const;
    // Adds or replaces the trait of a live entity; a stale handle is a no-op.
    void put(std::uint64_t id, TraitIndex trait, Record values);
    // Stores the entry of a live entity in the projected trait's table; a stale handle is a no-op.
    void project(std::uint64_t id, TraitIndex trait, Record values);
    void clear_projected(TraitIndex trait);
    // Removes the trait and returns its last values; nullopt when the entity lacks it. Rows whose
    // end at this entity then lacks its end trait go with it.
    std::optional<Record> take(std::uint64_t id, TraitIndex trait);
    // The trait's values on a live entity that carries it, or null.
    template <typename Self>
    [[nodiscard]] auto* record(this Self& self, std::uint64_t id, TraitIndex trait) {
        const auto lookup = [](auto& tables, auto outer, auto inner) {
            using Found      = decltype(&tables.begin()->second.begin()->second);
            const auto table = tables.find(outer);
            if (table == tables.end()) {
                return Found{nullptr};
            }
            const auto entry = table->second.find(inner);
            return entry == table->second.end() ? Found{nullptr} : &entry->second;
        };
        // P is keyed by trait then entity, the durable table the other way round.
        return self.schemas_.at(trait).projected ? lookup(self.projected_, trait, id) : lookup(self.traits_, id, trait);
    }

    [[nodiscard]] std::vector<std::uint64_t> live_entities() const;  // creation order
    // 1 + the creation ordinal, also once destroyed; 0 for an identity that never went live.
    [[nodiscard]] std::uint64_t rank(std::uint64_t id) const;
    // The identity that went live with this rank; 0 for a rank never given.
    [[nodiscard]] std::uint64_t identity_of_rank(std::uint64_t rank) const;
    [[nodiscard]] const std::string& origin(std::uint64_t id) const;
    // `#rank`, `#rank stale` or `none`, as the native world dump writes a handle.
    [[nodiscard]] std::string identity_text(std::uint64_t id) const;
    [[nodiscard]] std::vector<TraitIndex> traits_of(std::uint64_t id) const;  // durable, canonical order
    [[nodiscard]] const std::vector<TraitSchema>& schemas() const {
        return schemas_;
    }

    // Replaces the values of the row `(from, to)` in place, or appends it.
    void put_row(RelationIndex relation, std::uint64_t from, std::uint64_t to, Record values);
    // Erases the rows that match; a nullopt end matches any entity.
    void erase_rows(RelationIndex relation, std::optional<std::uint64_t> from, std::optional<std::uint64_t> to);
    // In position order.
    [[nodiscard]] const std::vector<RelationRow>& rows(RelationIndex relation) const {
        return rows_.at(relation);
    }
    [[nodiscard]] const std::vector<RelationSchema>& relations() const {
        return relations_;
    }

    // One line per live entity, then one per marker trait, state slot and field, by creation rank;
    // then each relation's rows in position order, one line per row and one per field.
    [[nodiscard]] std::string dump() const;

private:
    std::vector<TraitSchema> schemas_;
    std::vector<RelationSchema> relations_;
    std::vector<std::vector<RelationRow>> rows_;
    std::map<std::uint64_t, std::uint64_t> ordinals_;  // live identity -> creation ordinal
    std::map<std::uint64_t, std::uint64_t> ranks_;     // every identity that went live -> its rank
    std::vector<std::uint64_t> by_rank_;               // rank - 1 -> identity
    std::map<std::uint64_t, std::string> origins_;
    std::map<std::uint64_t, std::map<TraitIndex, Record>> traits_;
    std::map<TraitIndex, std::map<std::uint64_t, Record>> projected_;  // P
    std::uint64_t issued_       = 0;
    std::uint64_t next_ordinal_ = 0;
};

}  // namespace cactus::interp
