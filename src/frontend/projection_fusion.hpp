#pragma once

#include "frontend/semantic_analyzer.hpp"

#include <unordered_set>
#include <vector>

namespace cactus {

// Projected traits no archetype, `add`, durable write, native creation or `single` gives an entity.
[[nodiscard]] std::unordered_set<SymbolId> frame_only_traits(const DecoratedProgram& program);

// Records in `program.fusion` each projection its readers can compute from the row instead.
void plan_projection_fusion(DecoratedProgram& program);

[[nodiscard]] const FusionPlan* fusion_plan_of(const DecoratedProgram& program, const SymbolId& trait);
[[nodiscard]] bool is_fused_projector(const DecoratedProgram& program, const HandlerIdentity& handler);
// The fused traits `reader` reads, in plan order.
[[nodiscard]] std::vector<const FusionPlan*> fused_reads_of(const DecoratedProgram& program,
                                                            const HandlerIdentity& reader);

}  // namespace cactus
