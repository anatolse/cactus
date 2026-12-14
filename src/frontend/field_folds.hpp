#pragma once

#include "frontend/keep_inputs.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace cactus {

// Phase handlers that write the same fields by overwrites and joins, with no reader of a field
// between two of its writers. They run as one unit: for the entities whose inputs changed, and
// readers learn only the net change of each field.
struct FieldFold {
    std::vector<TraitFieldRef> fields;     // by keep_field_key
    std::vector<HandlerIdentity> members;  // in the phase's stable topological order
    std::vector<std::vector<std::size_t>> member_fields;  // per member, the indices of the fields it writes
};

struct FieldFolds {
    std::vector<FieldFold> folds;  // each of two members or more
    std::unordered_map<HandlerIdentity, std::size_t, HandlerIdentityHash> fold_of;
    // A delta or full writer that shares a field with another but is in no fold: the first reason.
    std::unordered_map<HandlerIdentity, std::string, HandlerIdentityHash> left_out;

    [[nodiscard]] const FieldFold* find(const HandlerIdentity& handler) const;
};

[[nodiscard]] FieldFolds field_folds(const DecoratedProgram& program,
                                     const TraitLookup& find_trait,
                                     const HandlerLookups& lookups);

// `Trait.field, Trait.field` for a report line.
[[nodiscard]] std::string fold_fields_spelling(const FieldFold& fold);

}  // namespace cactus
