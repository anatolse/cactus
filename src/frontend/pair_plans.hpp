#pragma once

#include "common/error_reporter.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <optional>

namespace cactus {

// Whether `handler` of a pair rule can fold its older or newer matches in one walk. Needs the
// contract's equality join and reduction.
[[nodiscard]] std::optional<PrefixFold> derive_prefix_fold(const RuleNode& rule,
                                                           const EventHandlerNode& handler,
                                                           const HandlerContract& contract);

[[nodiscard]] inline bool folds_in_one_walk(const HandlerContract& contract) {
    return contract.prefix_fold.has_value() && contract.prefix_fold->blocker.empty();
}

// Bounds product passes whose binding only named entities can fill, using
// `program.reachability` when it was derived, then warns once per pair rule
// still planned as a product.
void finalize_pair_plans(DecoratedProgram& program, ErrorReporter& errors);

}  // namespace cactus
