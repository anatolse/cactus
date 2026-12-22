#pragma once

#include "backends/interp/program_index.hpp"

#include <optional>

namespace cactus::interp {

// An extern rule's handler whose contract has no writes, projections, emits or commands.
[[nodiscard]] bool is_world_neutral(const HandlerNode& handler);

// The reference definition of an extern rule; none when the interpreter has none.
[[nodiscard]] std::optional<ReferenceStep> reference_step(const SymbolId& rule);

}  // namespace cactus::interp
