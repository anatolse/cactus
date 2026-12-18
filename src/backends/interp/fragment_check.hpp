#pragma once

#include "backends/interp/program_index.hpp"
#include "common/error_reporter.hpp"

namespace cactus::interp {

// Reports, located, every construct a reachable part of the program uses that the reference
// interpreter does not model. Returns false when it reported any.
bool check_fragment(const ProgramIndex& index, ErrorReporter& errors);

}  // namespace cactus::interp
