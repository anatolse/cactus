#pragma once

#include "frontend/semantic_analyzer.hpp"

#include <expected>
#include <string>
#include <string_view>
#include <unordered_map>

namespace cactus {

// The access method a backend chose for each handler's pass, by handler canonical id.
using PassMethods = std::unordered_map<std::string, std::string>;

// For every phase and host-event root of a linked program, the handlers it can
// activate in schedule order, each with its cost term in entity populations and the
// method in `methods`, then the root's cascade depth and delayed cycles. Needs `program.ast`.
[[nodiscard]] std::string cost_report(const DecoratedProgram& program, const PassMethods& methods = {});

// The static facts of each handler of the rule with canonical id `rule`, with its method
// in `methods` and the facts that allowed it; an error message when the program has no such
// rule. Needs `program.ast`.
[[nodiscard]] std::expected<std::string, std::string> explain_rule(const DecoratedProgram& program,
                                                                   std::string_view rule,
                                                                   const PassMethods& methods = {});

}  // namespace cactus
