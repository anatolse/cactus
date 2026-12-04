#pragma once

#include "common/error_reporter.hpp"
#include "frontend/semantic_analyzer.hpp"

namespace cactus {

// Records in `program.projection_phase` the one phase each projected trait's
// projectors run on. Reports a trait projected on two phase clocks, or on the
// host clock (`on load`, `on unload`, an external event), with a path to each.
void derive_projection_phases(DecoratedProgram& program, ErrorReporter& errors);

// Reports every way a projected trait could also be stored: an entity or
// template carrying it, `single`, native creation, `add`, `set`, `remove`,
// a durable write and `keep`, authored or extern.
void check_projected_storage(const DecoratedProgram& program, ErrorReporter& errors);

}  // namespace cactus
