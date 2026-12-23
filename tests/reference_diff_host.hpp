#pragma once

// Seeded host edits for the reference comparison: each edit holds only commands a rule of the
// fixture could issue, with values like the fixture's own.

#include "backends/interp/interpreter.hpp"
#include "common/duration.hpp"
#include "environment.hpp"
#include "common/persistence_metadata.hpp"
#include "frontend/symbol_identity.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cactus_test::reference_diff {

namespace interp = cactus::interp;

constexpr const char* kSeedVariable = "CACTUS_REFERENCE_DIFF_SEED";

// splitmix64: the same sequence on every platform and standard library.
class SplitMix64 {
public:
    explicit SplitMix64(std::uint64_t seed) : state_(seed) {}

    std::uint64_t next() {
        state_ += 0x9E3779B97F4A7C15ULL;
        auto z = state_;
        z      = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        z      = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31U);
    }
    // Uniform in [0, bound) for a bound above 0.
    std::size_t below(std::size_t bound) {
        return static_cast<std::size_t>(next() % bound);
    }

private:
    std::uint64_t state_;
};

inline std::uint64_t fnv1a(std::string_view text) {
    std::uint64_t hash = 0xCBF29CE484222325ULL;
    for (const char c : text) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 0x100000001B3ULL;
    }
    return hash;
}

// The seed from the environment when it is set, else from the test target's name.
inline std::uint64_t seed_for(std::string_view target) {
    const auto given = cactus_test::environment_value(kSeedVariable);
    if (!given.empty()) {
        return std::strtoull(given.c_str(), nullptr, 10);
    }
    return fnv1a(target);
}

struct FieldFacts {
    std::string name;
    cactus::TypeKind kind = cactus::TypeKind::Unknown;
    bool is_let           = false;
    bool supported        = false;  // a value both sides can take
    std::optional<cactus::SymbolId> enumeration;
    std::vector<std::string> members;
};

struct TraitFacts {
    std::vector<FieldFacts> fields;
    bool single    = false;
    bool whole     = false;            // every field supported, so a whole value can be given
    bool container = false;            // some range reads it, so only a made entity gets it
    std::vector<std::size_t> ranged;   // indexes into `fields`
    std::optional<std::string> state;  // of a variant: its state's slot
};

// A state by its slot's canonical id; variants are canonical ids too.
struct StateFacts {
    std::set<std::string> variants;
    std::set<std::string> finals;
    std::map<std::string, std::set<std::string>> exits;
    bool arrows = false;
};

struct RelationFacts {
    std::string from_trait;
    std::string to_trait;
    bool from_one = false;
    bool to_one   = false;
    std::vector<FieldFacts> fields;
};

struct ReachSet {
    std::set<std::string> traits;
    std::set<std::string> free;
};

// What a host edit may name, read from the program.
struct HostFacts {
    std::map<std::string, TraitFacts> traits;        // the fixture's own traits a rule could write
    std::map<std::string, StateFacts> states;        // the fixture's own states
    std::map<std::string, RelationFacts> relations;  // the fixture's own stored relations
    std::map<std::string, std::vector<ReachSet>> origins;
    bool structural = false;  // reachability was derived, so traits and rows may change
};

inline std::vector<FieldFacts> field_facts(const cactus::DecoratedProgram& program,
                                           const std::vector<cactus::ResolvedField>& fields) {
    using cactus::TypeKind;
    std::vector<FieldFacts> facts;
    for (const auto& field : fields) {
        FieldFacts fact{.name = field.name, .kind = field.type.kind, .is_let = field.is_let};
        switch (field.type.kind) {
            case TypeKind::Bool:
            case TypeKind::Int:
            case TypeKind::Float:
            case TypeKind::EntityId:
            case TypeKind::Duration:
            case TypeKind::Vec2:
            case TypeKind::Vec3:
            case TypeKind::Color:
                fact.supported = true;
                break;
            case TypeKind::Enum: {
                if (!field.type.symbol_id.has_value()) {
                    break;
                }
                const auto canonical = cactus::make_canonical_id(*field.type.symbol_id);
                const auto found     = program.enums.find(canonical);
                if (found != program.enums.end() && !canonical.starts_with("std.")) {
                    fact.supported   = true;
                    fact.enumeration = field.type.symbol_id;
                    fact.members     = found->second.variants;
                }
                break;
            }
            default:
                break;
        }
        facts.push_back(std::move(fact));
    }
    return facts;
}

inline std::set<std::string> canonical_set(const std::vector<cactus::SymbolId>& symbols) {
    std::set<std::string> names;
    for (const auto& symbol : symbols) {
        names.insert(cactus::make_canonical_id(symbol));
    }
    return names;
}

inline StateFacts state_facts(const cactus::ResolvedState& state) {
    const auto canonical = [&](const std::string& variant) {
        return cactus::make_canonical_id(cactus::state_variant_trait(*state.symbol_id, variant));
    };
    StateFacts facts{.arrows = state.has_arrows()};
    for (const auto& variant : state.variants) {
        const auto name = canonical(variant.name);
        facts.variants.insert(name);
        if (variant.is_final) {
            facts.finals.insert(name);
        }
        for (const auto& exit : variant.exits) {
            facts.exits[name].insert(canonical(exit.variant));
        }
    }
    return facts;
}

// The traits the ranges of `program` read.
inline std::set<std::string> container_traits(const cactus::DecoratedProgram& program) {
    std::set<std::string> containers;
    for (const auto& trait : program.traits | std::views::values) {
        for (const auto& field : trait.fields) {
            if (field.range.has_value()) {
                containers.merge(canonical_set(field.range->containers));
            }
        }
    }
    return containers;
}

inline HostFacts host_facts(const cactus::DecoratedProgram& program) {
    HostFacts facts;
    const auto& reach = program.reachability;
    facts.structural  = reach.derived;
    const auto singles    = canonical_set(reach.single_traits);
    const auto containers = container_traits(program);
    for (const auto& state : program.states | std::views::values) {
        if (state.symbol_id.has_value() && !cactus::make_canonical_id(*state.symbol_id).starts_with("std.")) {
            facts.states.emplace(cactus::make_canonical_id(cactus::state_slot_trait(*state.symbol_id)), state_facts(state));
        }
    }
    for (const auto& [_, trait] : program.traits) {
        if (trait.is_stdlib || !trait.symbol_id.has_value() || trait.kept_by.has_value() || trait.is_state_slot() ||
            trait.lost_link.has_value() || trait.is_dimensioned() || program.projection_phase.contains(*trait.symbol_id)) {
            continue;
        }
        TraitFacts fact{.fields    = field_facts(program, trait.fields),
                        .single    = trait.is_single || singles.contains(trait.canonical_id),
                        .container = containers.contains(trait.canonical_id)};
        for (std::size_t index = 0; index < trait.fields.size(); ++index) {
            if (trait.fields[index].range.has_value()) {
                fact.ranged.push_back(index);
            }
        }
        if (trait.state.has_value()) {
            fact.state = cactus::make_canonical_id(cactus::state_slot_trait(*trait.state));
        }
        fact.whole = std::ranges::all_of(fact.fields, &FieldFacts::supported);
        facts.traits.emplace(trait.canonical_id, std::move(fact));
    }
    for (const auto& [_, relation] : program.relations) {
        if (relation.kept_by.has_value() || relation.derivation.has_value() || relation.canonical_id.starts_with("std.")) {
            continue;
        }
        RelationFacts fact{.from_trait = cactus::make_canonical_id(relation.from.trait),
                           .to_trait   = cactus::make_canonical_id(relation.to.trait),
                           .from_one   = relation.from.one,
                           .to_one     = relation.to.one,
                           .fields     = field_facts(program, relation.fields)};
        if (std::ranges::all_of(fact.fields, &FieldFacts::supported)) {
            facts.relations.emplace(relation.canonical_id, std::move(fact));
        }
    }
    for (const auto& origin : reach.origins) {
        auto& sets = facts.origins[cactus::canonical_node_string(origin.node)];
        for (const auto& set : origin.trait_sets) {
            sets.push_back(ReachSet{.traits = canonical_set(set.traits), .free = canonical_set(set.free)});
        }
    }
    return facts;
}

// The world as the generator sees it: entities and rows by creation rank, and the field
// values of the traits a host edit may write. An `entity_id` value is the interpreter's identity.
struct ViewEntity {
    std::uint64_t rank = 0;
    std::string origin;
    std::set<std::string> traits;
    std::map<std::string, interp::Fields> values;
};

struct ViewRow {
    std::uint64_t from = 0;
    std::uint64_t to   = 0;
    interp::Fields values;
};

struct WorldView {
    std::vector<ViewEntity> entities;  // creation order
    std::map<std::string, std::vector<ViewRow>> rows;
};

inline WorldView view_of(const interp::Interpreter& interpreter, const HostFacts& facts) {
    WorldView view;
    for (auto& entity : interpreter.entities()) {
        ViewEntity seen{.rank = entity.rank, .origin = entity.origin, .traits = {}, .values = {}};
        for (const auto& trait : entity.traits) {
            seen.traits.insert(trait);
            const auto found = facts.traits.find(trait);
            if (found == facts.traits.end()) {
                continue;
            }
            auto& values = seen.values[trait];
            for (const auto& field : found->second.fields) {
                if (field.supported) {
                    values.emplace_back(field.name, interpreter.field(entity.identity, trait, field.name));
                }
            }
        }
        view.entities.push_back(std::move(seen));
    }
    for (const auto& relation : facts.relations | std::views::keys) {
        auto& rows = view.rows[relation];
        for (auto& row : interpreter.rows(relation)) {
            rows.push_back(ViewRow{
                .from = interpreter.rank(row.from), .to = interpreter.rank(row.to), .values = std::move(row.values)});
        }
    }
    return view;
}

inline const interp::Value* field_of(const interp::Fields& fields, std::string_view name) {
    const auto found = std::ranges::find(fields, name, &interp::Fields::value_type::first);
    return found == fields.end() ? nullptr : &found->second;
}

// The variant of the state `slot` that `traits` hold.
inline std::optional<std::string> variant_in(const HostFacts& facts,
                                             const std::set<std::string>& traits,
                                             const std::string& slot) {
    const auto& variants = facts.states.at(slot).variants;
    const auto found     = std::ranges::find_if(variants, [&](const std::string& name) { return traits.contains(name); });
    return found == variants.end() ? std::nullopt : std::optional(*found);
}

// `traits` after `add trait` or `remove trait`, as R8 changes them; a final variant is never left.
inline std::set<std::string> traits_after(const HostFacts& facts,
                                          std::set<std::string> traits,
                                          const std::string& trait,
                                          bool adds) {
    const auto fact    = facts.traits.find(trait);
    const auto slot    = adds && fact != facts.traits.end() ? fact->second.state : std::optional(trait);
    const bool stateful = slot.has_value() && facts.states.contains(*slot);
    const auto held    = stateful ? variant_in(facts, traits, *slot) : std::nullopt;
    if (held.has_value() && facts.states.at(*slot).finals.contains(*held)) {
        return traits;
    }
    if (held.has_value()) {
        traits.erase(*held);
    }
    if (!adds) {
        traits.erase(trait);
        return traits;
    }
    if (stateful) {
        traits.insert(*slot);
    }
    traits.insert(trait);
    return traits;
}

// Applies an edit's structure and values to a view, as R8 would: the working copy the generator checks against.
inline void apply_to(WorldView& view, const interp::HostCommand& command, const HostFacts& facts) {
    using Kind        = interp::HostCommandKind;
    const auto entity = std::ranges::find(view.entities, command.rank, &ViewEntity::rank);
    switch (command.kind) {
        case Kind::Set: {
            auto& values = entity->values[command.trait];
            for (const auto& [name, value] : command.fields) {
                const auto found = std::ranges::find(values, name, &interp::Fields::value_type::first);
                if (found != values.end()) {
                    found->second = value;
                }
            }
            return;
        }
        case Kind::Add:
        case Kind::Remove: {
            const bool adds   = command.kind == Kind::Add;
            const auto before = std::exchange(entity->traits, traits_after(facts, entity->traits, command.trait, adds));
            const auto& slot  = adds ? facts.traits.at(command.trait).state : std::nullopt;
            const auto held   = slot.has_value() ? variant_in(facts, before, *slot) : std::nullopt;
            if (adds && !(held.has_value() && facts.states.at(*slot).finals.contains(*held))) {
                entity->values[command.trait] = command.fields;
            }
            const auto lost = [&](const std::string& trait) {
                return before.contains(trait) && !entity->traits.contains(trait);
            };
            std::erase_if(entity->values, [&](const auto& carried) { return lost(carried.first); });
            for (auto& [relation, rows] : view.rows) {
                const auto& fact = facts.relations.at(relation);
                std::erase_if(rows, [&](const ViewRow& row) {
                    return (row.from == command.rank && lost(fact.from_trait)) ||
                           (row.to == command.rank && lost(fact.to_trait));
                });
            }
            return;
        }
        case Kind::AddRow: {
            auto& rows       = view.rows[command.relation];
            const auto found = std::ranges::find_if(
                rows, [&](const ViewRow& row) { return row.from == command.rank && row.to == command.to_rank; });
            if (found != rows.end()) {
                found->values = command.fields;
            } else {
                rows.push_back(ViewRow{.from = command.rank, .to = command.to_rank, .values = command.fields});
            }
            return;
        }
        case Kind::RemoveRow:
            std::erase_if(view.rows[command.relation], [&](const ViewRow& row) {
                return row.from == command.rank && row.to == command.to_rank;
            });
            return;
    }
}

inline void apply_to(WorldView& view, const interp::HostEdit& edit, const HostFacts& facts) {
    for (const auto& command : edit) {
        apply_to(view, command, facts);
    }
}

// Whether an entity of `origin` may carry exactly `traits`: `traits ⊆ S ⊆ traits ∪ free` for one reachable set.
inline bool reachable(const HostFacts& facts, const std::string& origin, const std::set<std::string>& traits) {
    const auto found = facts.origins.find(origin);
    if (found == facts.origins.end()) {
        return false;
    }
    return std::ranges::any_of(found->second, [&](const ReachSet& set) {
        return std::ranges::includes(traits, set.traits) && std::ranges::all_of(traits, [&](const std::string& trait) {
                   return set.traits.contains(trait) || set.free.contains(trait);
               });
    });
}

class HostEditGenerator {
public:
    enum class Kind : std::uint8_t { Set, Replace, Add, Remove, AddRow, RemoveRow };
    static constexpr std::array<std::pair<Kind, std::size_t>, 6> kWeights{{{Kind::Set, 50},
                                                                           {Kind::Replace, 15},
                                                                           {Kind::Add, 10},
                                                                           {Kind::Remove, 10},
                                                                           {Kind::AddRow, 10},
                                                                           {Kind::RemoveRow, 5}}};
    static constexpr int kFirstEditFrame   = 2;
    static constexpr std::size_t kEditOdds = 4;  // one frame in this many gets an edit
    static constexpr std::size_t kMostCommands = 3;

    HostEditGenerator(HostFacts facts, std::uint64_t seed) : facts_(std::move(facts)), rng_(seed), seed_(seed) {}

    [[nodiscard]] std::uint64_t seed() const {
        return seed_;
    }
    [[nodiscard]] const HostFacts& facts() const {
        return facts_;
    }

    // Whether the seed puts an edit before `frame`; never before the first edit frame.
    bool edits_before(int frame) {
        return frame >= kFirstEditFrame && rng_.below(kEditOdds) == 0;
    }

    // The edit to submit before `frame`: empty before the first edit frame and on frames the seed skips.
    interp::HostEdit before_frame(int frame, const WorldView& world) {
        return edits_before(frame) ? edit(world) : interp::HostEdit{};
    }

    // One to three commands, each legal in the world the commands before it leave; empty when none is.
    interp::HostEdit edit(const WorldView& world) {
        const auto count = 1 + rng_.below(kMostCommands);
        auto work        = world;
        interp::HostEdit edit;
        for (std::size_t index = 0; index < count; ++index) {
            auto command = next_command(world, work);
            if (!command.has_value()) {
                break;
            }
            apply_to(work, *command, facts_);
            edit.push_back(std::move(*command));
            if (may_fail(edit.back())) {
                break;
            }
        }
        return edit;
    }

private:
    // An `add` whose range check may fail, which would leave a later command in an unforeseen world.
    [[nodiscard]] bool may_fail(const interp::HostCommand& command) const {
        return command.kind == interp::HostCommandKind::Add && !facts_.traits.at(command.trait).ranged.empty();
    }

    std::optional<interp::HostCommand> next_command(const WorldView& world, const WorldView& work) {
        std::size_t total = 0;
        for (const auto& weight : kWeights | std::views::values) {
            total += weight;
        }
        auto pick         = rng_.below(total);
        std::size_t first = 0;
        while (pick >= kWeights.at(first).second) {
            pick -= kWeights.at(first).second;
            ++first;
        }
        for (std::size_t step = 0; step < kWeights.size(); ++step) {
            const auto kind = kWeights.at((first + step) % kWeights.size()).first;
            if (!facts_.structural && kind != Kind::Set) {
                continue;
            }
            if (auto command = command_of(kind, world, work)) {
                return command;
            }
        }
        return std::nullopt;
    }

    std::optional<interp::HostCommand> command_of(Kind kind, const WorldView& world, const WorldView& work) {
        switch (kind) {
            case Kind::Set:
                return set_command(world, work);
            case Kind::Replace:
                return add_command(world, work, true);
            case Kind::Add:
                return add_command(world, work, false);
            case Kind::Remove:
                return remove_command(work);
            case Kind::AddRow:
                return add_row_command(world, work);
            case Kind::RemoveRow:
                return remove_row_command(work);
        }
        return std::nullopt;
    }

    template <typename T>
    std::optional<T> choose(const std::vector<T>& candidates) {
        if (candidates.empty()) {
            return std::nullopt;
        }
        return candidates[rng_.below(candidates.size())];
    }

    // Distinct values of `trait.field` on carriers other than `rank`, in creation order.
    static std::vector<interp::Value> other_values(const WorldView& world,
                                                   std::uint64_t rank,
                                                   const std::string& trait,
                                                   const std::string& field) {
        std::vector<interp::Value> values;
        for (const auto& entity : world.entities) {
            const auto carried = entity.values.find(trait);
            if (entity.rank == rank || carried == entity.values.end()) {
                continue;
            }
            const auto* value = field_of(carried->second, field);
            if (value != nullptr && std::ranges::none_of(values, [&](const interp::Value& seen) {
                    return interp::values_equal(seen, *value);
                })) {
                values.push_back(*value);
            }
        }
        return values;
    }

    float shifted(float value) {
        if (value == 0.0F) {
            return 1.0F;
        }
        return rng_.below(2) == 0 ? value * 1.25F : value * 0.75F;
    }

    std::optional<interp::Value> shift(const FieldFacts& field, const interp::Value& value) {
        using cactus::TypeKind;
        switch (field.kind) {
            case TypeKind::Int: {
                const auto step = static_cast<int>(1 + rng_.below(3));
                return interp::Value{rng_.below(2) == 0 ? value.as<int>() + step : value.as<int>() - step};
            }
            case TypeKind::Float:
                return interp::Value{shifted(value.as<float>())};
            case TypeKind::Bool:
                return interp::Value{!value.as<bool>()};
            case TypeKind::Enum: {
                const auto& current = value.as<interp::EnumValue>();
                if (field.members.size() < 2) {
                    return std::nullopt;
                }
                const auto offset = 1 + rng_.below(field.members.size() - 1);
                const auto index  = (static_cast<std::size_t>(current.index) + offset) % field.members.size();
                return interp::Value{interp::EnumValue{
                    .enum_id = current.enum_id, .index = static_cast<std::int32_t>(index), .member = field.members[index]}};
            }
            case TypeKind::Duration: {
                const auto step = cactus::kDurationUnitsPerSecond / 60;
                return interp::Value{cactus::Duration{rng_.below(2) == 0 ? value.as<cactus::Duration>().units + step
                                                                         : value.as<cactus::Duration>().units - step}};
            }
            case TypeKind::Vec2: {
                const auto v = value.as<Vector2>();
                return interp::Value{Vector2{.x = shifted(v.x), .y = shifted(v.y)}};
            }
            case TypeKind::Vec3: {
                const auto v = value.as<Vector3>();
                return interp::Value{Vector3{.x = shifted(v.x), .y = shifted(v.y), .z = shifted(v.z)}};
            }
            case TypeKind::Color: {
                const auto c = value.as<CactusColor>();
                return interp::Value{CactusColor{.r = shifted(c.r), .g = shifted(c.g), .b = shifted(c.b), .a = shifted(c.a)}};
            }
            default:
                return std::nullopt;  // an entity_id is only ever copied
        }
    }

    std::optional<interp::HostCommand> set_command(const WorldView& world, const WorldView& work) {
        struct Candidate {
            std::uint64_t rank;
            std::string trait;
            const FieldFacts* field;
            const interp::Value* current;
        };
        // Two distinct values of an `entity_id` field are enough to know whether a copy differs.
        std::map<std::pair<std::string, std::string>, std::vector<interp::Value>> handles;
        for (const auto& entity : world.entities) {
            for (const auto& [trait, values] : entity.values) {
                for (const auto& [name, value] : values) {
                    auto& seen = handles[{trait, name}];
                    if (value.is<interp::EntityValue>() && seen.size() < 2 &&
                        std::ranges::none_of(seen, [&](const interp::Value& v) { return interp::values_equal(v, value); })) {
                        seen.push_back(value);
                    }
                }
            }
        }
        std::vector<Candidate> candidates;
        for (const auto& entity : work.entities) {
            for (const auto& [trait, values] : entity.values) {
                const auto& fact = facts_.traits.at(trait);
                for (const auto& field : fact.fields) {
                    const auto* current = field_of(values, field.name);
                    if (field.is_let || !field.supported || current == nullptr) {
                        continue;
                    }
                    if (field.kind == cactus::TypeKind::EntityId &&
                        !std::ranges::any_of(handles[{trait, field.name}],
                                             [&](const interp::Value& v) { return !interp::values_equal(v, *current); })) {
                        continue;
                    }
                    candidates.push_back(
                        Candidate{.rank = entity.rank, .trait = trait, .field = &field, .current = current});
                }
            }
        }
        const auto chosen = choose(candidates);
        if (!chosen.has_value()) {
            return std::nullopt;
        }
        auto copies = other_values(world, chosen->rank, chosen->trait, chosen->field->name);
        std::erase_if(copies, [&](const interp::Value& value) { return interp::values_equal(value, *chosen->current); });
        std::optional<interp::Value> value;
        if (!copies.empty() && (chosen->field->kind == cactus::TypeKind::EntityId || rng_.below(4) != 0)) {
            value = copies[rng_.below(copies.size())];
        } else {
            value = shift(*chosen->field, *chosen->current);
        }
        if (!value.has_value()) {
            return std::nullopt;
        }
        return interp::HostCommand{.kind   = interp::HostCommandKind::Set,
                                   .rank   = chosen->rank,
                                   .trait  = chosen->trait,
                                   .fields = {{chosen->field->name, std::move(*value)}}};
    }

    // Ranks of the entities of `world` that carry `trait` with values, other than `rank`.
    static std::vector<const ViewEntity*> sources(const WorldView& world, const std::string& trait, std::uint64_t rank) {
        std::vector<const ViewEntity*> found;
        for (const auto& entity : world.entities) {
            if (entity.rank != rank && entity.values.contains(trait)) {
                found.push_back(&entity);
            }
        }
        return found;
    }

    std::optional<interp::HostCommand> add_command(const WorldView& world, const WorldView& work, bool replace) {
        std::map<std::string, std::size_t> with_values;
        for (const auto& entity : world.entities) {
            for (const auto& trait : entity.values | std::views::keys) {
                ++with_values[trait];
            }
        }
        const auto has_source = [&](const std::string& trait, std::uint64_t rank) {
            const auto own = std::ranges::find(world.entities, rank, &ViewEntity::rank);
            return with_values[trait] > (own != world.entities.end() && own->values.contains(trait) ? 1U : 0U);
        };
        std::vector<std::pair<std::uint64_t, std::string>> candidates;
        for (const auto& entity : work.entities) {
            for (const auto& [trait, fact] : facts_.traits) {
                const bool carried = entity.traits.contains(trait);
                if (carried != replace || !fact.whole || fact.container) {
                    continue;
                }
                if (!fact.fields.empty() && !has_source(trait, entity.rank)) {
                    continue;
                }
                if (!replace && !legal_addition(work, entity, trait, fact)) {
                    continue;
                }
                candidates.emplace_back(entity.rank, trait);
            }
        }
        const auto chosen = choose(candidates);
        if (!chosen.has_value()) {
            return std::nullopt;
        }
        interp::Fields fields;
        if (!facts_.traits.at(chosen->second).fields.empty()) {
            const auto from = sources(world, chosen->second, chosen->first);
            fields          = from[rng_.below(from.size())]->values.at(chosen->second);
        }
        const auto& ranged = facts_.traits.at(chosen->second).ranged;
        if (!ranged.empty() && rng_.below(3) == 0) {
            const auto field = ranged[rng_.below(ranged.size())];
            fields[field].second = *shift(facts_.traits.at(chosen->second).fields[field], fields[field].second);
        }
        return interp::HostCommand{.kind   = interp::HostCommandKind::Add,
                                   .rank   = chosen->first,
                                   .trait  = chosen->second,
                                   .fields = std::move(fields)};
    }

    [[nodiscard]] bool legal_addition(const WorldView& work, const ViewEntity& entity, const std::string& trait, const TraitFacts& fact) const {
        if (fact.single && std::ranges::any_of(work.entities, [&](const ViewEntity& other) {
                return other.traits.contains(trait);
            })) {
            return false;
        }
        return follows_arrow(entity, trait, fact) &&
               reachable(facts_, entity.origin, traits_after(facts_, entity.traits, trait, true));
    }

    [[nodiscard]] bool follows_arrow(const ViewEntity& entity, const std::string& trait, const TraitFacts& fact) const {
        if (!fact.state.has_value()) {
            return true;
        }
        const auto& state = facts_.states.at(*fact.state);
        const auto from   = variant_in(facts_, entity.traits, *fact.state);
        if (!from.has_value() || !state.arrows || state.finals.contains(*from)) {
            return true;
        }
        const auto exits = state.exits.find(*from);
        return exits != state.exits.end() && exits->second.contains(trait);
    }

    std::optional<interp::HostCommand> remove_command(const WorldView& work) {
        std::vector<std::pair<std::uint64_t, std::string>> candidates;
        for (const auto& entity : work.entities) {
            for (const auto& trait : entity.traits) {
                const auto fact = facts_.traits.find(trait);
                const bool own  = fact == facts_.traits.end() ? facts_.states.contains(trait) : !fact->second.state.has_value();
                if (own && reachable(facts_, entity.origin, traits_after(facts_, entity.traits, trait, false))) {
                    candidates.emplace_back(entity.rank, trait);
                }
            }
        }
        const auto chosen = choose(candidates);
        if (!chosen.has_value()) {
            return std::nullopt;
        }
        return interp::HostCommand{.kind = interp::HostCommandKind::Remove, .rank = chosen->first, .trait = chosen->second};
    }

    static std::vector<std::uint64_t> carriers(const WorldView& work, const std::string& trait) {
        std::vector<std::uint64_t> ranks;
        for (const auto& entity : work.entities) {
            if (entity.traits.contains(trait)) {
                ranks.push_back(entity.rank);
            }
        }
        return ranks;
    }

    static constexpr int kRowTries = 16;

    // Ends are drawn uniformly from the end traits' carriers until a legal pair turns up.
    std::optional<interp::HostCommand> add_row_command(const WorldView& world, const WorldView& work) {
        struct Ends {
            std::string relation;
            std::vector<std::uint64_t> from;
            std::vector<std::uint64_t> to;
        };
        std::vector<Ends> relations;
        for (const auto& [relation, fact] : facts_.relations) {
            Ends ends{.relation = relation, .from = carriers(work, fact.from_trait), .to = carriers(work, fact.to_trait)};
            if (!ends.from.empty() && !ends.to.empty()) {
                relations.push_back(std::move(ends));
            }
        }
        for (int attempt = 0; attempt < kRowTries && !relations.empty(); ++attempt) {
            const auto& ends = relations[rng_.below(relations.size())];
            const auto from  = ends.from[rng_.below(ends.from.size())];
            const auto to    = ends.to[rng_.below(ends.to.size())];
            const auto& fact = facts_.relations.at(ends.relation);
            const auto found = work.rows.find(ends.relation);
            const auto taken = [&](bool one, std::uint64_t ViewRow::*end, std::uint64_t value) {
                return one && found != work.rows.end() && std::ranges::any_of(found->second, [&](const ViewRow& row) {
                           return row.*end == value && !(row.from == from && row.to == to);
                       });
            };
            if (taken(fact.from_one, &ViewRow::from, from) || taken(fact.to_one, &ViewRow::to, to)) {
                continue;
            }
            interp::Fields fields;
            const auto rows = world.rows.find(ends.relation);
            if (rows != world.rows.end() && !rows->second.empty()) {
                fields = rows->second[rng_.below(rows->second.size())].values;
            }
            return interp::HostCommand{.kind     = interp::HostCommandKind::AddRow,
                                       .rank     = from,
                                       .fields   = std::move(fields),
                                       .relation = ends.relation,
                                       .to_rank  = to};
        }
        return std::nullopt;
    }

    std::optional<interp::HostCommand> remove_row_command(const WorldView& work) {
        std::vector<std::pair<std::string, const ViewRow*>> candidates;
        for (const auto& [relation, rows] : work.rows) {
            for (const auto& row : rows) {
                candidates.emplace_back(relation, &row);
            }
        }
        const auto chosen = choose(candidates);
        if (!chosen.has_value()) {
            return std::nullopt;
        }
        return interp::HostCommand{.kind     = interp::HostCommandKind::RemoveRow,
                                   .rank     = chosen->second->from,
                                   .relation = chosen->first,
                                   .to_rank  = chosen->second->to};
    }

    HostFacts facts_;
    SplitMix64 rng_;
    std::uint64_t seed_;
};

// One line per command, for a failure report; `identity` writes an entity value.
inline std::string describe(const interp::HostEdit& edit, const std::function<std::string(std::uint64_t)>& identity) {
    std::string text;
    for (const auto& command : edit) {
        static constexpr std::array<std::string_view, 5> kNames{"set", "add", "remove", "add row", "remove row"};
        text += "  " + std::string(kNames.at(static_cast<std::size_t>(command.kind))) + " #" + std::to_string(command.rank);
        if (!command.relation.empty()) {
            text += " -> #" + std::to_string(command.to_rank) + " " + command.relation;
        } else {
            text += " " + command.trait;
        }
        for (const auto& [name, value] : command.fields) {
            text += " " + name + " = " + interp::value_text(value, identity);
        }
        text += "\n";
    }
    return text;
}

}  // namespace cactus_test::reference_diff
