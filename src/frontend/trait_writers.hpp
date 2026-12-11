#pragma once

#include "frontend/semantic_analyzer.hpp"

#include <functional>
#include <vector>

namespace cactus {

// Which writes count. By default every write of a trait does, and a projection does not.
struct TraitWriterFilter {
    // When set, a write counts only if this accepts the fields it can touch.
    std::function<bool(const SymbolId& trait, const FieldAccess& fields)> fields;
    bool projections = false;
};

[[nodiscard]] TraitWriters trait_writers(const DecoratedProgram& program,
                                         const std::vector<SymbolId>& traits,
                                         const TraitWriterFilter& filter = {});

// The predicate or reducer input a spatial join was recognized in; null when the rule has none.
[[nodiscard]] const ExprNode* spatial_join_root(const RuleNode& rule, const HandlerContract* contract);

// Records each spatial join binding's member writers in its contract. Needs `program.ast`.
void record_member_writers(DecoratedProgram& program);

}  // namespace cactus
