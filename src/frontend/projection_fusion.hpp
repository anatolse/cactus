#pragma once

#include "frontend/semantic_analyzer.hpp"

#include <vector>

namespace cactus {

// Records in `program.fusable` each projection its readers may compute from the row instead.
void plan_projection_fusion(DecoratedProgram& program);

[[nodiscard]] const FusionPlan* fusion_plan_of(const DecoratedProgram& program, const SymbolId& trait);
[[nodiscard]] bool is_fused_projector(const DecoratedProgram& program, const HandlerIdentity& handler);
// The fused traits `reader` reads, in plan order.
[[nodiscard]] std::vector<const FusionPlan*> fused_reads_of(const DecoratedProgram& program,
                                                            const HandlerIdentity& reader);

}  // namespace cactus
